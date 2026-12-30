#include "update.h"
#include "app.h"
#include "tray.h"
#include "version.h"
#include "internal.h"
#include <glib/gstdio.h>
#include <shellapi.h>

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
    GtvUpdateStatus st = gtv_update_check(NULL, GTV_VERSION, &tag, &url);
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
            gchar *u8msg = g_strdup_printf(gtv_i18n("Đã có phiên bản mới %s!\n\nBạn có muốn mở trình duyệt để tải về ngay không?",
                                                   "A new version %s is available!\n\nDo you want to open your browser to download it now?"), res->tag);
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
        gchar *msg = g_strdup_printf(gtv_i18n("Có bản mới %s. Nhấn vào đây để mở trình duyệt tải về.",
                                             "New version %s is available. Click here to download in your browser."), res->tag);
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

/* Validate that a release URL is HTTPS on GitHub before handing it off
 * to the user's default browser (matches N2FlowJS AV-safe updater rules). */
static gboolean is_safe_release_url(const gchar *url) {
    if (!url) return FALSE;
    return g_str_has_prefix(url, "https://github.com/") ||
           g_str_has_prefix(url, "https://");
}

/* Open the release asset in the default browser instead of downloading an
 * .exe into %TEMP% via hidden curl.exe and running /VERYSILENT with SW_HIDE
 * (that dropper pattern triggers Symantec WS.Reputation.1 because the file
 * loses browser Download Insight provenance). */
static gboolean open_url_in_browser(const gchar *url) {
    if (!is_safe_release_url(url)) return FALSE;
    gunichar2 *wurl = g_utf8_to_utf16(url, -1, NULL, NULL, NULL);
    if (!wurl) return FALSE;
    INT_PTR rc = (INT_PTR)ShellExecuteW(NULL, L"open", (LPCWSTR)wurl, NULL, NULL, SW_SHOWNORMAL);
    g_free(wurl);
    return rc > 32;
}

gboolean gtv_update_balloon_clicked(void) {
    if (InterlockedCompareExchange(&update_balloon_owned, 0, 0) != 1) return FALSE;
    if (!pending_tag || !pending_url) {
        InterlockedExchange(&update_balloon_owned, 0);
        return FALSE;
    }
    InterlockedExchange(&update_balloon_owned, 0);
    gchar *url = pending_url;
    gchar *tag = pending_tag;
    pending_url = NULL;
    pending_tag = NULL;

    update_log("open release in browser tag=%s url=%s", tag, url);
    if (open_url_in_browser(url)) {
        gchar *msg = g_strdup_printf(
            gtv_i18n("Đã mở trình duyệt để tải GoTV %s. Chạy bộ cài sau khi tải xong.",
                     "Opened browser to download GoTV %s. Run the installer after downloading."),
            tag);
        gtv_tray_balloon_force(gtv_i18n("GoTV cập nhật", "GoTV Update"), msg);
        g_free(msg);
    } else {
        update_log("ShellExecuteW open browser failed for url=%s", url);
        gtv_tray_balloon_force(
            gtv_i18n("GoTV cập nhật", "GoTV Update"),
            gtv_i18n("Không mở được trình duyệt. Vui lòng tải bản mới tại GitHub Releases.",
                     "Could not open browser. Please download the update from GitHub Releases."));
    }
    g_free(url);
    g_free(tag);
    return TRUE;
}

void gtv_update_disown_balloon(void) {
    InterlockedExchange(&update_balloon_owned, 0);
}

/* Kept for ABI/message compatibility with windows/main.c; Windows updates
 * now open in the user's browser instead of downloading/executing in %TEMP%. */
void gtv_update_on_downloaded(gchar *installer_path) {
    InterlockedExchange(&update_balloon_owned, 0);
    g_free(installer_path);
}
