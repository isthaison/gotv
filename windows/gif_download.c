#include "gif_download.h"
#include "version.h"
#include "internal.h"

#include <winhttp.h>
#include <glib.h>
#include <glib/gstdio.h>
#include <string.h>

#ifndef WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY
#define WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY 4
#endif

#define GIF_HOST       L"raw.githubusercontent.com"
#define GIF_REPO_PATH  "/isthaison/gotv"
#define GIF_MAX_BYTES  (8u * 1024u * 1024u)
#define MANIFEST_MAX   (64u * 1024u)
#define GIF_MAX_FILES  64u

typedef struct {
    HWND notify;
    UINT msg;
} DlJob;

static volatile LONG s_busy = 0;

BOOL gtv_gif_pack_downloading(void) {
    return InterlockedCompareExchange(&s_busy, 0, 0) != 0;
}

static HINTERNET open_session(void) {
    gunichar2 *ua = g_utf8_to_utf16("GoTV/" GTV_VERSION " (+" GTV_HOMEPAGE ")", -1, NULL, NULL, NULL);
    /* Automatic proxy (Win 8.1+) honours WPAD/PAC like Windows itself;
     * fall back to the WinHTTP default proxy on older systems. */
    HINTERNET s = WinHttpOpen((LPCWSTR)ua, WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                              WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!s)
        s = WinHttpOpen((LPCWSTR)ua, WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
                        WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    g_free(ua);
    if (s) WinHttpSetTimeouts(s, 10000, 10000, 15000, 20000);
    return s;
}

/* HTTPS GET; returns body on HTTP 200 within max_bytes, else NULL. */
static GBytes *http_get(HINTERNET session, const gchar *path, gsize max_bytes) {
    gunichar2 *wpath = g_utf8_to_utf16(path, -1, NULL, NULL, NULL);
    if (!wpath) return NULL;
    GBytes *result = NULL;
    HINTERNET conn = WinHttpConnect(session, GIF_HOST, INTERNET_DEFAULT_HTTPS_PORT, 0);
    HINTERNET req = conn ? WinHttpOpenRequest(conn, L"GET", (LPCWSTR)wpath, NULL,
                                              WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                                              WINHTTP_FLAG_SECURE) : NULL;
    if (req && WinHttpSendRequest(req, WINHTTP_NO_ADDITIONAL_HEADERS, 0,
                                  WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
        WinHttpReceiveResponse(req, NULL)) {
        DWORD status = 0, len = sizeof(status);
        if (WinHttpQueryHeaders(req, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                                WINHTTP_HEADER_NAME_BY_INDEX, &status, &len,
                                WINHTTP_NO_HEADER_INDEX) && status == 200) {
            GByteArray *buf = g_byte_array_new();
            gboolean ok = TRUE;
            for (;;) {
                DWORD avail = 0;
                if (!WinHttpQueryDataAvailable(req, &avail)) { ok = FALSE; break; }
                if (avail == 0) break;
                if (buf->len + (gsize)avail > max_bytes) { ok = FALSE; break; }
                guint old = buf->len;
                g_byte_array_set_size(buf, old + avail);
                DWORD got = 0;
                if (!WinHttpReadData(req, buf->data + old, avail, &got)) { ok = FALSE; break; }
                g_byte_array_set_size(buf, old + got);
            }
            if (ok && buf->len > 0)
                result = g_byte_array_free_to_bytes(buf);
            else
                g_byte_array_unref(buf);
        }
    }
    if (req) WinHttpCloseHandle(req);
    if (conn) WinHttpCloseHandle(conn);
    g_free(wpath);
    return result;
}

/* Only plain "name.gif" basenames: no paths, no traversal, no odd chars. */
static gboolean safe_gif_name(const gchar *name) {
    gsize n = name ? strlen(name) : 0;
    if (n < 5 || n > 64) return FALSE;
    if (g_ascii_strcasecmp(name + n - 4, ".gif") != 0) return FALSE;
    if (name[0] == '.') return FALSE;
    for (const gchar *p = name; *p; p++) {
        if (!(g_ascii_isalnum(*p) || *p == '_' || *p == '-' || *p == '.')) return FALSE;
    }
    return strstr(name, "..") == NULL;
}

static gboolean looks_like_gif(GBytes *b) {
    gsize n = 0;
    const guint8 *d = g_bytes_get_data(b, &n);
    return n >= 6 && (memcmp(d, "GIF87a", 6) == 0 || memcmp(d, "GIF89a", 6) == 0);
}

static gboolean key_exists(const gchar *key) {
    gchar *want = g_strdup_printf("::%s", key + strspn(key, ":"));
    gboolean found = FALSE;
    guint n = gtv_gif_count();
    for (guint i = 0; i < n && !found; i++) {
        const gchar *k = NULL;
        if (gtv_gif_get(i, &k, NULL) && k && g_ascii_strcasecmp(k, want) == 0)
            found = TRUE;
    }
    g_free(want);
    return found;
}

static gpointer dl_worker(gpointer data) {
    DlJob *job = data;
    guint installed = 0;
    gboolean ok = FALSE;
    HINTERNET session = open_session();
    if (session) {
        /* Same pack as this build first, then the main branch. */
        const gchar *refs[] = { "v" GTV_VERSION, "main" };
        const gchar *ref = NULL;
        GBytes *manifest = NULL;
        for (guint i = 0; i < G_N_ELEMENTS(refs) && !manifest; i++) {
            gchar *path = g_strdup_printf(GIF_REPO_PATH "/%s/data/gifs.txt", refs[i]);
            manifest = http_get(session, path, MANIFEST_MAX);
            g_free(path);
            if (manifest) ref = refs[i];
        }
        if (manifest) {
            gsize mlen = 0;
            const gchar *mdata = g_bytes_get_data(manifest, &mlen);
            gchar *text = g_strndup(mdata, mlen);
            gchar *dir = gtv_gif_dir();
            g_mkdir_with_parents(dir, 0755);
            GHashTable *fetched = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
            gchar **lines = g_strsplit_set(text, "\r\n", -1);
            for (guint i = 0; lines[i] && g_hash_table_size(fetched) <= GIF_MAX_FILES; i++) {
                gchar *line = g_strstrip(lines[i]);
                if (!*line || *line == '#') continue;
                gchar *sep = strchr(line, '=');
                if (!sep) continue;
                *sep = '\0';
                gchar *key = g_strstrip(line);
                gchar *file = g_strstrip(sep + 1);
                if (!*key || !safe_gif_name(file)) continue;

                gchar *dest = g_build_filename(dir, file, NULL);
                gboolean have = g_file_test(dest, G_FILE_TEST_IS_REGULAR) ||
                                g_hash_table_contains(fetched, file);
                if (!have) {
                    gchar *path = g_strdup_printf(GIF_REPO_PATH "/%s/data/gifs/%s", ref, file);
                    GBytes *gif = http_get(session, path, GIF_MAX_BYTES);
                    g_free(path);
                    if (gif && looks_like_gif(gif)) {
                        gsize glen = 0;
                        const gchar *gdata = g_bytes_get_data(gif, &glen);
                        have = g_file_set_contents(dest, gdata, (gssize)glen, NULL);
                    }
                    if (gif) g_bytes_unref(gif);
                }
                if (have) {
                    g_hash_table_add(fetched, g_strdup(file));
                    if (!key_exists(key) && gtv_gif_set(key, file))
                        installed++;
                }
                g_free(dest);
            }
            g_strfreev(lines);
            ok = g_hash_table_size(fetched) > 0;
            if (ok) gtv_gif_save(NULL);
            g_hash_table_unref(fetched);
            g_free(dir);
            g_free(text);
            g_bytes_unref(manifest);
        }
        WinHttpCloseHandle(session);
    }
    if (job->notify && IsWindow(job->notify))
        PostMessage(job->notify, job->msg, (WPARAM)installed, ok ? 0 : 1);
    g_free(job);
    InterlockedExchange(&s_busy, 0);
    return NULL;
}

void gtv_gif_pack_download_async(HWND notify, UINT msg) {
    if (InterlockedCompareExchange(&s_busy, 1, 0) != 0) return;
    DlJob *job = g_new0(DlJob, 1);
    job->notify = notify;
    job->msg = msg;
    GThread *th = g_thread_try_new("gtv-gif-dl", dl_worker, job, NULL);
    if (!th) {
        g_free(job);
        InterlockedExchange(&s_busy, 0);
        if (notify) PostMessage(notify, msg, 0, 1);
        return;
    }
    g_thread_unref(th);
}
