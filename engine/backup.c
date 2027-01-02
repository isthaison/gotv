/* Cross-platform single-file backup export/import for GoTV user data.
 *
 * Uses GLib's GKeyFile + Base64 encoding (zero external dependencies, immune
 * to CRLF/UTF-8/delimiter issues across Windows, Linux, and macOS).
 * Import strictly enforces an allowlist of known GoTV filenames so a crafted
 * backup file can never write outside the configuration directory.
 */
#include "internal.h"
#include <glib/gstdio.h>
#include <string.h>

static const gchar *const kBackupFiles[] = {
    "config",
    "macros.txt",
    "emojis.txt",
    "learned-words.txt",
    "learned-corrections.txt",
    "learned-ngrams.txt",
    "ngrams.txt",
    NULL
};

static gboolean is_allowed_backup_file(const gchar *name) {
    if (!name || !*name) return FALSE;
    for (int i = 0; kBackupFiles[i]; i++) {
        if (strcmp(name, kBackupFiles[i]) == 0) return TRUE;
    }
    return FALSE;
}

gint gtv_backup_export(const gchar *config_dir, const gchar *out_path, GError **error) {
    if (!out_path || !*out_path) {
        g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT,
                            "Missing backup output path");
        return -1;
    }

    gchar *dir = config_dir ? g_strdup(config_dir)
                            : gtv_user_path(g_get_user_config_dir(), NULL);
    GKeyFile *kf = g_key_file_new();
    g_key_file_set_integer(kf, "gotv-backup", "version", 1);

    GDateTime *now = g_date_time_new_now_utc();
    if (now) {
        gchar *iso = g_date_time_format(now, "%Y-%m-%dT%H:%M:%SZ");
        if (iso) {
            g_key_file_set_string(kf, "gotv-backup", "created_at", iso);
            g_free(iso);
        }
        g_date_time_unref(now);
    }

    gint exported = 0;
    for (int i = 0; kBackupFiles[i]; i++) {
        gchar *src = g_build_filename(dir, kBackupFiles[i], NULL);
        gchar *data = NULL;
        gsize len = 0;
        if (g_file_test(src, G_FILE_TEST_IS_REGULAR) &&
            g_file_get_contents(src, &data, &len, NULL)) {
            gchar *b64 = g_base64_encode((const guchar *)data, len);
            g_key_file_set_string(kf, "files", kBackupFiles[i], b64);
            g_free(b64);
            g_free(data);
            exported++;
        }
        g_free(src);
    }

    gchar *parent = g_path_get_dirname(out_path);
    g_mkdir_with_parents(parent, 0700);
    g_free(parent);

    gboolean ok = g_key_file_save_to_file(kf, out_path, error);
    g_key_file_free(kf);
    g_free(dir);
    return ok ? exported : -1;
}

gint gtv_backup_import(const gchar *config_dir, const gchar *in_path, GError **error) {
    if (!in_path || !*in_path) {
        g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT,
                            "Missing backup input path");
        return -1;
    }

    GKeyFile *kf = g_key_file_new();
    if (!g_key_file_load_from_file(kf, in_path, G_KEY_FILE_NONE, error)) {
        g_key_file_free(kf);
        return -1;
    }

    if (!g_key_file_has_group(kf, "gotv-backup")) {
        g_key_file_free(kf);
        g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA,
                            "Invalid GoTV backup file (missing [gotv-backup] header)");
        return -1;
    }

    gint version = g_key_file_get_integer(kf, "gotv-backup", "version", NULL);
    if (version != 1) {
        g_key_file_free(kf);
        g_set_error(error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED,
                    "Unsupported GoTV backup version: %d", version);
        return -1;
    }

    gchar *dir = config_dir ? g_strdup(config_dir)
                            : gtv_user_path(g_get_user_config_dir(), NULL);
    g_mkdir_with_parents(dir, 0700);

    gint imported = 0;
    if (g_key_file_has_group(kf, "files")) {
        gsize nkeys = 0;
        gchar **keys = g_key_file_get_keys(kf, "files", &nkeys, NULL);
        for (gsize i = 0; keys && keys[i]; i++) {
            const gchar *name = keys[i];
            if (!is_allowed_backup_file(name)) continue;

            gchar *b64 = g_key_file_get_string(kf, "files", name, NULL);
            if (!b64) continue;

            gsize out_len = 0;
            guchar *decoded = g_base64_decode(b64, &out_len);
            g_free(b64);
            if (!decoded) continue;

            gchar *dst = g_build_filename(dir, name, NULL);
            if (g_file_set_contents(dst, (const gchar *)decoded, (gssize)out_len, NULL)) {
                imported++;
            }
            g_free(dst);
            g_free(decoded);
        }
        g_strfreev(keys);
    }

    g_key_file_free(kf);
    g_free(dir);
    return imported;
}
