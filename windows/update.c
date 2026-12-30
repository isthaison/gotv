#include "update.h"
#include "app.h"
#include "tray.h"
#include "version.h"
#include "verdir.h"
#include "internal.h"
#include <glib/gstdio.h>
#include <shellapi.h>
#include <string.h>

#ifndef ERROR_VIRUS_INFECTED
#define ERROR_VIRUS_INFECTED 225L
#endif
#ifndef ERROR_CANCELLED
#define ERROR_CANCELLED 1223L
#endif

typedef struct { HWND notify; gboolean manual; } CheckJob;

static volatile LONG update_in_flight = 0;
static volatile DWORD update_flight_tick = 0;

/* Append-only diagnostic log next to the config, so a silent updater can
 * be diagnosed from %APPDATA%/gotv/update.log. Bounded size. */
static void update_log(const gchar *fmt, ...) {
    gchar *dir = gtv_user_path(g_get_user_config_dir(), NULL);
    g_mkdir_with_parents(dir, 0755);
    gchar *path = g_build_filename(dir, "update.log", NULL);
    g_free(dir);
    FILE *probe = g_fopen(path, "r");
    if (probe) {
        fseek(probe, 0, SEEK_END);
        if (ftell(probe) > 65536) {
            fclose(probe);
            g_remove(path);
            probe = NULL;
        } else fclose(probe);
    }
    FILE *f = g_fopen(path, "a");
    g_free(path);
    if (!f) return;
    GDateTime *now = g_date_time_new_now_local();
    gchar *ts = now ? g_date_time_format(now, "%Y-%m-%d %H:%M:%S") : g_strdup("?");
    fprintf(f, "[%s] ", ts);
    va_list args;
    va_start(args, fmt);
    vfprintf(f, fmt, args);
    va_end(args);
    fputc('\n', f);
    fclose(f);
    g_free(ts);
    if (now) g_date_time_unref(now);
}

/* Latest balloon ownership: the AI typo balloon and the update balloon
 * share one tray slot, so clicks are routed to whoever showed last. */
static volatile LONG update_balloon_owned = 0;

/* Pending update behind the balloon: click downloads and installs it. */
static gchar *pending_tag = NULL;
static gchar *pending_url = NULL;
static gchar *last_download_tag = NULL;

/* Return {app} root when running inside a side-by-side {app}\ver\<V>\gotv.exe
 * layout (where {app}\current.txt and {app}\gtv_tsf.dll already exist), else NULL. */
static gchar *update_side_by_side_root(void) {
    WCHAR wmod[MAX_PATH] = {0};
    if (!GetModuleFileNameW(NULL, wmod, MAX_PATH)) return NULL;
    gchar *mod = g_utf16_to_utf8((const gunichar2 *)wmod, -1, NULL, NULL, NULL);
    if (!mod) return NULL;
    gchar *appdir = gtv_app_dir_for_module(mod);
    g_free(mod);
    if (!appdir) return NULL;
    gchar *cur = g_build_filename(appdir, "current.txt", NULL);
    gchar *stub = g_build_filename(appdir, "gtv_tsf.dll", NULL);
    gboolean ok = g_file_test(cur, G_FILE_TEST_IS_REGULAR) &&
                  g_file_test(stub, G_FILE_TEST_IS_REGULAR);
    g_free(cur);
    g_free(stub);
    if (!ok) {
        g_free(appdir);
        return NULL;
    }
    return appdir;
}

static gboolean zip_asset_match(const gchar *asset_name, const gchar *tag_version, gpointer user_data) {
    (void)user_data;
    if (!asset_name || !tag_version) return FALSE;
    while (*tag_version == 'v' || *tag_version == 'V') tag_version++;
    gchar *want = g_strdup_printf("gotv-%s-x64-update.zip", tag_version);
    gboolean ok = (strcmp(asset_name, want) == 0);
    g_free(want);
    return ok;
}

/* Write NTFS :Zone.Identifier stream so Symantec Download Insight / SmartScreen
 * sees verified github.com origin provenance instead of "Download site: Not available". */
static void write_github_zone_identifier(const gchar *dest_utf8, const gchar *source_url) {
    if (!dest_utf8 || !*dest_utf8 || !source_url || !*source_url) return;
    gchar *ads_u8 = g_strdup_printf("%s:Zone.Identifier", dest_utf8);
    gunichar2 *wads = g_utf8_to_utf16(ads_u8, -1, NULL, NULL, NULL);
    g_free(ads_u8);
    if (!wads) return;
    HANDLE h = CreateFileW((LPCWSTR)wads, GENERIC_WRITE, FILE_SHARE_READ, NULL,
                           CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    g_free(wads);
    if (h == INVALID_HANDLE_VALUE) return;
    gchar *zone = g_strdup_printf(
        "[ZoneTransfer]\r\n"
        "ZoneId=3\r\n"
        "ReferrerUrl=https://github.com/isthaison/gotv/releases\r\n"
        "HostUrl=%s\r\n",
        source_url);
    DWORD written = 0;
    WriteFile(h, zone, (DWORD)strlen(zone), &written, NULL);
    CloseHandle(h);
    g_free(zone);
}

/* Dedicated staging folder under {app}\updates (never %TEMP%, which triggers
 * aggressive Symantec SEP WS.Reputation.1 dropper quarantine rules). */
static gchar *update_staging_dir(void) {
    gchar *root = update_side_by_side_root();
    gchar *dir = NULL;
    if (root) {
        dir = g_build_filename(root, "updates", NULL);
        g_free(root);
        if (g_mkdir_with_parents(dir, 0755) == 0)
            return dir;
        g_free(dir);
    }
    gchar *cfg = gtv_user_path(g_get_user_config_dir(), "updates");
    if (cfg && g_mkdir_with_parents(cfg, 0755) == 0)
        return cfg;
    g_free(cfg);
    return NULL;
}

static gpointer check_worker(gpointer data) {
    CheckJob *job = data;
    gchar *tag = NULL, *url = NULL;
    /* Diagnose the usual "check network" cause before hitting GitHub:
     * missing curl, env override, proxy. All goes to update.log. */
    gchar *curl_path = g_find_program_in_path("curl.exe");
    if (!curl_path) curl_path = g_find_program_in_path("curl");
    update_log("check env url=%s repo=%s https_proxy=%s http_proxy=%s curl=%s",
               g_getenv("GTV_UPDATE_URL") ? g_getenv("GTV_UPDATE_URL") : "-",
               g_getenv("GTV_UPDATE_REPO") ? g_getenv("GTV_UPDATE_REPO") : "-",
               g_getenv("HTTPS_PROXY") ? g_getenv("HTTPS_PROXY") : "-",
               g_getenv("HTTP_PROXY") ? g_getenv("HTTP_PROXY") : "-",
               curl_path ? curl_path : "NOT-FOUND");
    g_free(curl_path);

    /* Side-by-side installs prefer gotv-<V>-x64-update.zip (unpacked signed
     * binaries extracted directly into {app}\ver\<V>\ without running an LZMA
     * setup.exe self-extractor from %TEMP%); fall back to setup.exe if absent. */
    GtvUpdateStatus st = GTV_UPDATE_ERROR;
    gchar *app_root = update_side_by_side_root();
    if (app_root) {
        st = gtv_update_check_full(NULL, GTV_VERSION, zip_asset_match, NULL, &tag, &url);
        g_free(app_root);
        if (st == GTV_UPDATE_ERROR) {
            g_clear_pointer(&tag, g_free);
            g_clear_pointer(&url, g_free);
            st = gtv_update_check(NULL, GTV_VERSION, &tag, &url);
        }
    } else {
        st = gtv_update_check(NULL, GTV_VERSION, &tag, &url);
    }
    update_log("check done manual=%d status=%d tag=%s url=%s",
                   job->manual, (gint)st, tag ? tag : "-", url ? url : "-");
    /* Dictionary refresh rides the same (throttled) check: the dict-vi.txt
     * release asset upgrades the offline word list without an app update. */
    if (gtv_dict_update_check(NULL))
        update_log("dictionary refreshed from GitHub (tag %s)", gtv_dict_tag());
    if (st == GTV_UPDATE_ERROR)
        update_log("check error detail: %s", gtv_update_last_error());
    if (st == GTV_UPDATE_ERROR)
        update_log("hint: run curl manually: curl --fail --location https://api.github.com/repos/isthaison/gotv/releases/latest");
    GtvUpdateResult *res = g_new(GtvUpdateResult, 1);
    res->status = (gint)st;
    res->tag = tag;
    res->url = url;
    if (job->notify)
        PostMessage(job->notify, WM_GTV_UPDATE_RESULT, (WPARAM)job->manual, (LPARAM)res);
    else {
        g_free(tag); g_free(url); g_free(res);
    }
    g_free(job);
    InterlockedExchange(&update_in_flight, 0);
    return NULL;
}

void gtv_update_check_async(HWND notify, gboolean manual) {
    if (manual) {
        /* Manual checks always run; auto-checks honour the 24h throttle. */
    } else if (!gtv_update_should_autocheck()) {
        return;
    } else {
        gtv_update_mark_checked();
    }
    if (InterlockedCompareExchange(&update_in_flight, 1, 0) != 0) {
        /* A previous worker should always reset the slot; reclaim it if
         * it has been stuck longer than any check may take, so one wedged
         * run can never silence the updater until restart. */
        if ((DWORD)(GetTickCount() - update_flight_tick) < 120000) return;
        update_log("stale check slot reclaimed");
        InterlockedExchange(&update_in_flight, 0);
        if (InterlockedCompareExchange(&update_in_flight, 1, 0) != 0) return;
    }
    update_flight_tick = GetTickCount();
    update_log("check start manual=%d version=%s", manual, GTV_VERSION);
    CheckJob *job = g_new0(CheckJob, 1);
    job->notify = notify;
    job->manual = manual;
    GThread *th = g_thread_new("gtv-update-check", check_worker, job);
    if (!th) {
        g_free(job);
        InterlockedExchange(&update_in_flight, 0);
        return;
    }
    g_thread_unref(th);
}

void gtv_update_on_result(GtvUpdateResult *res, gboolean manual) {
    if (!res) return;
    if (res->status == GTV_UPDATE_AVAILABLE && res->tag && res->url) {
        g_free(pending_tag); g_free(pending_url);
        pending_tag = g_strdup(res->tag);
        pending_url = g_strdup(res->url);
        InterlockedExchange(&update_balloon_owned, 1);
        update_log("update available: %s", res->tag);
        if (manual) {
            gchar *u8msg = g_strdup_printf(gtv_i18n("Đã có phiên bản mới %s!\n\nBạn có muốn tải về và cài đặt ngay bây giờ không?",
                                                   "A new version %s is available!\n\nDo you want to download and install it now?"), res->tag);
            gunichar2 *wmsg = g_utf8_to_utf16(u8msg, -1, NULL, NULL, NULL);
            gunichar2 *wtitle = g_utf8_to_utf16(gtv_i18n("Cập nhật GoTV", "GoTV Update"), -1, NULL, NULL, NULL);
            int ret = MessageBoxW(g_app.hwnd_main, (LPCWSTR)wmsg, (LPCWSTR)wtitle, MB_YESNO | MB_ICONQUESTION | MB_TOPMOST);
            g_free(u8msg); g_free(wmsg); g_free(wtitle);
            if (ret == IDYES) {
                gtv_update_balloon_clicked();
                g_free(res->tag); g_free(res->url); g_free(res);
                return;
            }
        }
        gchar *msg = g_strdup_printf(gtv_i18n("Có bản mới %s. Nhấn vào đây để tải và cài đặt.",
                                             "New version %s is available. Click here to download and install."), res->tag);
        update_log("balloon shown: update available %s", res->tag);
        gtv_tray_balloon_force(gtv_i18n("GoTV cập nhật", "GoTV Update"), msg);
        g_free(msg);
    } else if (manual) {
        InterlockedExchange(&update_balloon_owned, 0);
        if (res->status == GTV_UPDATE_CURRENT) {
            update_log("check result: up to date %s", GTV_VERSION);
            gchar *u8msg = g_strdup_printf(gtv_i18n("Bạn đang dùng phiên bản mới nhất (%s).",
                                                   "You are using the latest version (%s)."), GTV_VERSION);
            gunichar2 *wmsg = g_utf8_to_utf16(u8msg, -1, NULL, NULL, NULL);
            gunichar2 *wtitle = g_utf8_to_utf16(gtv_i18n("Cập nhật GoTV", "GoTV Update"), -1, NULL, NULL, NULL);
            MessageBoxW(g_app.hwnd_main, (LPCWSTR)wmsg, (LPCWSTR)wtitle, MB_OK | MB_ICONINFORMATION | MB_TOPMOST);
            g_free(u8msg); g_free(wmsg); g_free(wtitle);
        } else {
            update_log("check result: check error");
            /* Name the real directory instead of guessing %APPDATA%: glib
             * resolves the user config dir elsewhere on Windows, so the
             * hardcoded path pointed at a folder that does not exist. */
            gchar *dir = gtv_app_config_dir();
            gchar *u8msg = g_strdup_printf(gtv_i18n("Không kiểm tra được bản mới. Có thể do mạng, proxy hoặc "
                                                   "GitHub API đang giới hạn truy cập.\n\nChi tiết trong "
                                                   "%s\\update.log\n(chạy: curl --fail https://api.github.com/repos/isthaison/gotv/releases/latest để kiểm tra).",
                                                   "Unable to check for updates. This may be due to network, proxy or "
                                                   "GitHub API rate limiting.\n\nDetails in "
                                                   "%s\\update.log\n(run: curl --fail https://api.github.com/repos/isthaison/gotv/releases/latest to check)."),
                                          dir ? dir : "?");
            g_free(dir);
            gunichar2 *wmsg = g_utf8_to_utf16(u8msg, -1, NULL, NULL, NULL);
            gunichar2 *wtitle = g_utf8_to_utf16(gtv_i18n("Cập nhật GoTV", "GoTV Update"), -1, NULL, NULL, NULL);
            MessageBoxW(g_app.hwnd_main, (LPCWSTR)wmsg, (LPCWSTR)wtitle, MB_OK | MB_ICONWARNING | MB_TOPMOST);
            g_free(u8msg); g_free(wmsg); g_free(wtitle);
        }
    }
    g_free(res->tag); g_free(res->url); g_free(res);
}

static gpointer download_worker(gpointer data) {
    gchar *url = data;
    gchar *name = g_path_get_basename(url);
    const gchar *safe_name = (name && *name) ? name : "gotv-update.bin";
    gchar *sdir = update_staging_dir();
    gchar *dest = NULL;
    if (sdir) {
        dest = g_build_filename(sdir, safe_name, NULL);
        g_free(sdir);
    } else {
        WCHAR tdir[MAX_PATH];
        if (GetTempPathW(MAX_PATH, tdir)) {
            gunichar2 *wname = g_utf8_to_utf16(safe_name, -1, NULL, NULL, NULL);
            WCHAR *wfull = g_new(WCHAR, MAX_PATH + 256);
            swprintf(wfull, MAX_PATH + 256, L"%ls%ls", tdir, (WCHAR *)wname);
            g_free(wname);
            dest = g_utf16_to_utf8(wfull, -1, NULL, NULL, NULL);
            g_free(wfull);
        }
    }
    g_free(name);
    update_log("downloading %s to %s", url, dest ? dest : "null");
    gboolean ok = dest && gtv_update_download(url, dest);
    if (ok)
        write_github_zone_identifier(dest, url);
    update_log("download finished: ok=%d dest=%s", ok, dest ? dest : "null");
    g_free(url);
    if (ok && g_app.hwnd_main) {
        PostMessage(g_app.hwnd_main, WM_GTV_UPDATE_DOWNLOADED, 0, (LPARAM)dest);
    } else {
        update_log("download failed or main window missing");
        gtv_tray_balloon_force(gtv_i18n("GoTV cập nhật", "GoTV Update"),
                               gtv_i18n("Tải bản mới thất bại. Vui lòng thử lại sau.", "Failed to download update. Please try again later."));
        g_free(dest);
    }
    return NULL;
}

gboolean gtv_update_balloon_clicked(void) {
    if (InterlockedCompareExchange(&update_balloon_owned, 0, 0) != 1) return FALSE;
    if (!pending_tag || !pending_url) {
        InterlockedExchange(&update_balloon_owned, 0);
        return FALSE;
    }
    /* The balloon slot now belongs to the download progress message. */
    gchar *msg = g_strdup_printf(gtv_i18n("Đang tải bản %s...", "Downloading version %s..."), pending_tag);
    update_log("download start tag=%s", pending_tag);
    gtv_tray_balloon_force(gtv_i18n("GoTV cập nhật", "GoTV Update"), msg);
    g_free(msg);
    gchar *url = pending_url;
    pending_url = NULL;
    g_free(last_download_tag);
    last_download_tag = pending_tag;
    pending_tag = NULL;
    GThread *th = g_thread_new("gtv-update-dl", download_worker, url);
    if (!th) {
        g_free(url);
        InterlockedExchange(&update_balloon_owned, 0);
        return TRUE;
    }
    g_thread_unref(th);
    return TRUE;
}

void gtv_update_disown_balloon(void) {
    InterlockedExchange(&update_balloon_owned, 0);
}

static BOOL run_wait_hidden(WCHAR *cmd_mutable, DWORD timeout_ms, DWORD *out_exit) {
    if (out_exit) *out_exit = (DWORD)-1;
    STARTUPINFOW si;
    PROCESS_INFORMATION pi;
    ZeroMemory(&si, sizeof(si));
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    ZeroMemory(&pi, sizeof(pi));
    if (!CreateProcessW(NULL, cmd_mutable, NULL, NULL, FALSE, CREATE_NO_WINDOW,
                        NULL, NULL, &si, &pi))
        return FALSE;
    DWORD w = WaitForSingleObject(pi.hProcess, timeout_ms);
    DWORD code = (DWORD)-1;
    if (w == WAIT_OBJECT_0 && GetExitCodeProcess(pi.hProcess, &code)) {
        if (out_exit) *out_exit = code;
    }
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return (w == WAIT_OBJECT_0 && code == 0);
}

static void update_hkcu_run_if_present(const gchar *exe_utf8) {
    if (!exe_utf8 || !*exe_utf8) return;
    HKEY hk = NULL;
    if (RegOpenKeyExW(HKEY_CURRENT_USER,
                      L"Software\\Microsoft\\Windows\\CurrentVersion\\Run",
                      0, KEY_QUERY_VALUE | KEY_SET_VALUE, &hk) != ERROR_SUCCESS)
        return;
    DWORD type = 0, cb = 0;
    if (RegQueryValueExW(hk, L"GoTV", NULL, &type, NULL, &cb) == ERROR_SUCCESS &&
        type == REG_SZ) {
        gchar *quoted = g_strdup_printf("\"%s\"", exe_utf8);
        gunichar2 *wq = g_utf8_to_utf16(quoted, -1, NULL, NULL, NULL);
        if (wq) {
            RegSetValueExW(hk, L"GoTV", 0, REG_SZ, (const BYTE *)wq,
                           (DWORD)((wcslen((LPCWSTR)wq) + 1) * sizeof(WCHAR)));
            g_free(wq);
        }
        g_free(quoted);
    }
    RegCloseKey(hk);
}

/* Extract gotv-<V>-x64-update.zip directly into {app}\ver\<V>\, switch
 * current.txt, and launch the new gotv.exe --takeover. Rolls back current.txt
 * immediately if endpoint antivirus blocks the new executable. */
static BOOL update_apply_zip_payload(const gchar *zip_path, DWORD *out_gle) {
    if (out_gle) *out_gle = 0;
    gchar *app_root = update_side_by_side_root();
    if (!app_root) return FALSE;

    const gchar *raw_ver = last_download_tag ? last_download_tag : "";
    while (*raw_ver == 'v' || *raw_ver == 'V') raw_ver++;
    gchar *ver = (*raw_ver) ? g_strdup(raw_ver) : NULL;
    if (!ver) {
        /* Infer version from filename gotv-<V>-x64-update.zip */
        gchar *base = g_path_get_basename(zip_path);
        if (base && g_str_has_prefix(base, "gotv-")) {
            const gchar *end = strstr(base + 5, "-x64-update.zip");
            if (end && end > base + 5)
                ver = g_strndup(base + 5, (gsize)(end - (base + 5)));
        }
        g_free(base);
    }
    if (!ver || !*ver) {
        update_log("zip update: could not determine target version for %s", zip_path);
        g_free(ver);
        g_free(app_root);
        return FALSE;
    }

    gunichar2 *wzip = g_utf8_to_utf16(zip_path, -1, NULL, NULL, NULL);
    gunichar2 *wroot = g_utf8_to_utf16(app_root, -1, NULL, NULL, NULL);
    if (!wzip || !wroot) {
        g_free(wzip); g_free(wroot); g_free(ver); g_free(app_root);
        return FALSE;
    }

    /* Extract using built-in System32\tar.exe (Win10 1803+ / Win11), fallback PowerShell */
    WCHAR sysdir[MAX_PATH] = {0};
    GetSystemDirectoryW(sysdir, MAX_PATH);
    WCHAR cmd[3 * MAX_PATH + 160];
    swprintf(cmd, G_N_ELEMENTS(cmd), L"\"%ls\\tar.exe\" -xf \"%ls\" -C \"%ls\"",
             sysdir, (LPCWSTR)wzip, (LPCWSTR)wroot);
    DWORD exit_code = (DWORD)-1;
    BOOL extracted = run_wait_hidden(cmd, 60000, &exit_code);
    if (!extracted) {
        update_log("tar.exe extract failed (exit=%lu), falling back to Expand-Archive",
                   (unsigned long)exit_code);
        swprintf(cmd, G_N_ELEMENTS(cmd),
                 L"\"%ls\\WindowsPowerShell\\v1.0\\powershell.exe\" -NoProfile -NonInteractive "
                 L"-Command \"Expand-Archive -LiteralPath '%ls' -DestinationPath '%ls' -Force\"",
                 sysdir, (LPCWSTR)wzip, (LPCWSTR)wroot);
        extracted = run_wait_hidden(cmd, 90000, &exit_code);
    }
    g_free(wzip);
    g_free(wroot);
    g_remove(zip_path);

    gchar *new_exe = g_build_filename(app_root, "ver", ver, "gotv.exe", NULL);
    gchar *new_dll = g_build_filename(app_root, "ver", ver, "gtv_engine.dll", NULL);
    if (!extracted || !g_file_test(new_exe, G_FILE_TEST_IS_REGULAR) ||
        !g_file_test(new_dll, G_FILE_TEST_IS_REGULAR)) {
        update_log("zip update verification failed extracted=%d exe=%s", extracted, new_exe);
        g_free(new_exe); g_free(new_dll); g_free(ver); g_free(app_root);
        return FALSE;
    }
    g_free(new_dll);

    gchar *cur_file = g_build_filename(app_root, "current.txt", NULL);
    gchar *old_cur = NULL;
    g_file_get_contents(cur_file, &old_cur, NULL, NULL);
    if (!g_file_set_contents(cur_file, ver, -1, NULL)) {
        update_log("zip update: could not write %s", cur_file);
        g_free(old_cur); g_free(cur_file); g_free(new_exe); g_free(ver); g_free(app_root);
        return FALSE;
    }

    gunichar2 *wnew_exe = g_utf8_to_utf16(new_exe, -1, NULL, NULL, NULL);
    SHELLEXECUTEINFOW sei;
    memset(&sei, 0, sizeof(sei));
    sei.cbSize = sizeof(sei);
    sei.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_FLAG_NO_UI;
    sei.lpVerb = L"open";
    sei.lpFile = (LPCWSTR)wnew_exe;
    sei.lpParameters = L"--takeover";
    sei.nShow = SW_SHOWNORMAL;

    BOOL launched = ShellExecuteExW(&sei);
    DWORD gle = launched ? 0 : GetLastError();
    if (launched) {
        if (sei.hProcess) CloseHandle(sei.hProcess);
        update_hkcu_run_if_present(new_exe);
        update_log("zip update succeeded: switched current.txt -> %s and launched takeover", ver);
    } else {
        if (out_gle) *out_gle = gle;
        update_log("zip update takeover blocked gle=%lu — rolling back current.txt to %s",
                   (unsigned long)gle, old_cur ? old_cur : GTV_VERSION);
        g_file_set_contents(cur_file, (old_cur && *old_cur) ? old_cur : GTV_VERSION, -1, NULL);
    }

    g_free(wnew_exe);
    g_free(old_cur);
    g_free(cur_file);
    g_free(new_exe);
    g_free(ver);
    g_free(app_root);
    return launched;
}

/* Launch the downloaded installer (fallback for legacy layouts or releases without -update.zip).
 * Runs from {app}\updates with normal /SILENT progress UI and :Zone.Identifier provenance.
 * Does NOT retry hidden CreateProcessW on ERROR_VIRUS_INFECTED (225) / ERROR_ACCESS_DENIED (5). */
static BOOL update_launch_installer(const gchar *installer_path, DWORD *out_gle) {
    if (out_gle) *out_gle = 0;
    gunichar2 *winstaller = g_utf8_to_utf16(installer_path, -1, NULL, NULL, NULL);
    if (!winstaller) return FALSE;

    gchar *sdir = update_staging_dir();
    gchar *log_u8 = sdir ? g_build_filename(sdir, "gtv-update-install.log", NULL) : NULL;
    g_free(sdir);
    gunichar2 *wlog_path = log_u8 ? g_utf8_to_utf16(log_u8, -1, NULL, NULL, NULL) : NULL;
    g_free(log_u8);

    WCHAR wparams[MAX_PATH + 80];
    if (wlog_path)
        swprintf(wparams, G_N_ELEMENTS(wparams), L"/SILENT /NORESTART /LOG=\"%ls\"", (LPCWSTR)wlog_path);
    else
        wcscpy(wparams, L"/SILENT /NORESTART");
    g_free(wlog_path);

    update_log("installer launching %s flags=%ls", installer_path, (LPCWSTR)wparams);

    SHELLEXECUTEINFOW sei;
    memset(&sei, 0, sizeof(sei));
    sei.cbSize = sizeof(sei);
    sei.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_FLAG_NO_UI;
    sei.lpVerb = L"open";
    sei.lpFile = (LPCWSTR)winstaller;
    sei.lpParameters = wparams;
    sei.nShow = SW_SHOWNORMAL;

    BOOL launched = FALSE;
    DWORD gle = 0;
    if (ShellExecuteExW(&sei)) {
        if (sei.hProcess) CloseHandle(sei.hProcess);
        launched = TRUE;
        update_log("ShellExecuteExW launched installer");
    } else {
        gle = GetLastError();
        if (out_gle) *out_gle = gle;
        update_log("ShellExecuteExW failed gle=%lu", (unsigned long)gle);
    }

    /* Only try CreateProcessW when ShellExecute failed for a non-AV/non-policy reason */
    if (!launched && gle != ERROR_ACCESS_DENIED && gle != ERROR_VIRUS_INFECTED &&
        gle != ERROR_CANCELLED) {
        WCHAR cmd[2 * MAX_PATH + 160];
        swprintf(cmd, G_N_ELEMENTS(cmd), L"\"%ls\" %ls",
                 (LPCWSTR)winstaller, (LPCWSTR)wparams);
        STARTUPINFOW si;
        PROCESS_INFORMATION pi;
        ZeroMemory(&si, sizeof(si));
        si.cb = sizeof(si);
        ZeroMemory(&pi, sizeof(pi));
        if (CreateProcessW(NULL, cmd, NULL, NULL, FALSE, 0,
                           NULL, NULL, &si, &pi)) {
            if (pi.hThread) CloseHandle(pi.hThread);
            if (pi.hProcess) CloseHandle(pi.hProcess);
            launched = TRUE;
            update_log("CreateProcessW launched installer");
        } else {
            gle = GetLastError();
            if (out_gle) *out_gle = gle;
            update_log("CreateProcessW failed gle=%lu", (unsigned long)gle);
        }
    }

    g_free(winstaller);
    return launched;
}

void gtv_update_on_downloaded(gchar *installer_path) {
    InterlockedExchange(&update_balloon_owned, 0);
    if (!installer_path || !*installer_path) {
        update_log("download failed");
        gtv_tray_balloon_force(gtv_i18n("GoTV cập nhật", "GoTV Update"),
                               gtv_i18n("Tải bản mới thất bại. Thử lại sau.", "Failed to download update. Try again later."));
        g_free(installer_path);
        return;
    }
    gtv_tray_balloon_force(gtv_i18n("GoTV cập nhật", "GoTV Update"),
                           gtv_i18n("Đang cài đặt phiên bản mới...", "Installing new version..."));

    DWORD gle = 0;
    BOOL is_zip = g_str_has_suffix(installer_path, ".zip") || g_str_has_suffix(installer_path, ".ZIP");
    BOOL ok = is_zip ? update_apply_zip_payload(installer_path, &gle)
                     : update_launch_installer(installer_path, &gle);
    if (!ok) {
        update_log("update apply failed is_zip=%d gle=%lu; keeping current GoTV running",
                   is_zip, (unsigned long)gle);
        const gchar *tag = (last_download_tag && *last_download_tag) ? last_download_tag : "latest";
        gchar *rel_url = (strcmp(tag, "latest") == 0)
            ? g_strdup("https://github.com/isthaison/gotv/releases/latest")
            : g_strdup_printf("https://github.com/isthaison/gotv/releases/tag/%s%s",
                              (*tag == 'v' || *tag == 'V') ? "" : "v", tag);
        gchar *u8msg = g_strdup_printf(
            gtv_i18n("Phần mềm bảo mật (ví dụ Symantec WS.Reputation.1 / Endpoint Protection) đã chặn file cập nhật mới do mã băm vừa phát hành chưa có độ phổ biến trên đám mây.\n\n"
                     "Phiên bản GoTV hiện tại (%s) vẫn được giữ nguyên và hoạt động bình thường.\n\n"
                     "Bạn có muốn mở trang GitHub Releases trên trình duyệt để tải trực tiếp (kèm chữ ký nguồn github.com) không?",
                     "Endpoint security software (e.g. Symantec WS.Reputation.1) blocked the newly published update binary because its cloud prevalence score is still new.\n\n"
                     "Your current GoTV (%s) remains intact and running.\n\n"
                     "Would you like to open the GitHub Releases page in your browser to download it directly?"),
            GTV_VERSION);
        gunichar2 *wmsg = g_utf8_to_utf16(u8msg, -1, NULL, NULL, NULL);
        gunichar2 *wtitle = g_utf8_to_utf16(gtv_i18n("Cập nhật GoTV bị chặn bởi Antivirus", "GoTV Update Blocked by Antivirus"), -1, NULL, NULL, NULL);
        int ret = MessageBoxW(g_app.hwnd_main, (LPCWSTR)wmsg, (LPCWSTR)wtitle,
                              MB_YESNO | MB_ICONWARNING | MB_TOPMOST);
        g_free(u8msg);
        g_free(wmsg);
        g_free(wtitle);
        if (ret == IDYES) {
            gunichar2 *wurl = g_utf8_to_utf16(rel_url, -1, NULL, NULL, NULL);
            if (wurl) {
                ShellExecuteW(NULL, L"open", (LPCWSTR)wurl, NULL, NULL, SW_SHOWNORMAL);
                g_free(wurl);
            }
        }
        g_free(rel_url);
        g_free(installer_path);
        /* Do NOT call PostQuitMessage(0) on failure — keep the working tray alive! */
        return;
    }
    g_free(installer_path);
    if (!is_zip) {
        /* For setup.exe, quit so Inno can finish cleanly; for zip updates,
         * the newly launched gotv.exe --takeover signals our takeover event. */
        Sleep(500);
        PostQuitMessage(0);
    }
}
