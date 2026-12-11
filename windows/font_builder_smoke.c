#include "font_builder.h"

#include <glib/gstdio.h>
#include <string.h>
#include <windows.h>

static void
remove_directory_contents(const gchar *directory)
{
    GDir *dir = g_dir_open(directory, 0, NULL);
    if (!dir)
        return;
    const gchar *name;
    while ((name = g_dir_read_name(dir))) {
        gchar *path = g_build_filename(directory, name, NULL);
        g_remove(path);
        g_free(path);
    }
    g_dir_close(dir);
    g_rmdir(directory);
}

int
main(int argc, char **argv)
{
    if (argc != 3) {
        g_printerr("usage: %s <source-ttf> <new-output-directory>\n", argv[0]);
        return 2;
    }
    const gchar *source = argv[1];
    const gchar *output_dir = argv[2];
    if (g_file_test(output_dir, G_FILE_TEST_EXISTS)) {
        g_printerr("output directory must not already exist\n");
        return 2;
    }

    GError *error = NULL;
    GPtrArray *variants = gtv_font_builder_discover_family(source, &error);
    if (!variants) {
        g_printerr("family discovery failed: %s\n", error->message);
        g_clear_error(&error);
        return 1;
    }
    if (variants->len != 18) {
        g_printerr("expected 18 Prompt variants, discovered %u\n", variants->len);
        g_ptr_array_unref(variants);
        return 1;
    }
    gchar *selected[2] = {NULL, NULL};
    for (guint i = 0; i < variants->len; ++i) {
        GtvFontVariant *variant = g_ptr_array_index(variants, i);
        if (g_strrstr(variant->style, "Regular"))
            selected[0] = g_strdup(variant->path);
        if (g_strrstr(variant->style, "Bold"))
            selected[1] = g_strdup(variant->path);
    }
    if (!selected[0] || !selected[1]) {
        g_printerr("font family is missing regular or bold variants\n");
        g_free(selected[0]);
        g_free(selected[1]);
        g_ptr_array_unref(variants);
        return 1;
    }
    GPtrArray *generated = gtv_font_builder_generate_variants(
        (const gchar *const *)selected, 2, output_dir, 3, &error);
    g_ptr_array_unref(variants);
    if (!generated) {
        g_printerr("font generation failed: %s\n", error ? error->message : "unknown error");
        g_clear_error(&error);
        remove_directory_contents(output_dir);
        g_free(selected[0]);
        g_free(selected[1]);
        return 1;
    }
    gboolean ok = generated->len == 2;
    gchar *mismatch_dir = g_strdup_printf("%s-mismatch", output_dir);
    const gchar *mixed_paths[] = {source,
                                  ((GtvGeneratedFont *)g_ptr_array_index(generated, 0))->path};
    GPtrArray *mixed = gtv_font_builder_generate_variants(mixed_paths, 2,
                                                           mismatch_dir, 3, &error);
    ok = ok && mixed == NULL && error != NULL &&
         !g_file_test(mismatch_dir, G_FILE_TEST_EXISTS);
    g_clear_error(&error);
    if (mixed)
        g_ptr_array_unref(mixed);
    g_free(mismatch_dir);
    gboolean saw_bold = FALSE;
    for (guint i = 0; ok && i < generated->len; ++i) {
        GtvGeneratedFont *font = g_ptr_array_index(generated, i);
        GtvGeneratedFont *inspected = gtv_font_builder_inspect(font->path, &error);
        if (!inspected) {
            g_printerr("generated font inspection failed: %s\n", error->message);
            g_clear_error(&error);
            ok = FALSE;
            break;
        }
        ok = inspected->charset == 3 &&
             g_strcmp0(inspected->family, font->family) == 0 &&
             g_strcmp0(font->family, "Prompt-VIQR") == 0;
        gunichar2 *wide_path = g_utf8_to_utf16(font->path, -1, NULL, NULL, NULL);
        if (!wide_path || !AddFontResourceExW((LPCWSTR)wide_path, FR_PRIVATE, NULL)) {
            g_printerr("Windows could not load generated font %s\n", font->path);
            ok = FALSE;
        } else {
            RemoveFontResourceExW((LPCWSTR)wide_path, FR_PRIVATE, NULL);
        }
        g_free(wide_path);
        if (g_strrstr(inspected->style, "Bold"))
            saw_bold = TRUE;
        gtv_generated_font_free(inspected);
    }
    gchar *shared_license = g_build_filename(output_dir, "Prompt-VIQR-OFL.txt", NULL);
    GDir *license_dir = g_dir_open(output_dir, 0, &error);
    guint license_count = 0;
    if (!license_dir) {
        g_printerr("could not inspect generated licenses: %s\n",
                   error ? error->message : "unknown error");
        g_clear_error(&error);
        ok = FALSE;
    } else {
        const gchar *name;
        while ((name = g_dir_read_name(license_dir))) {
            if (g_str_has_suffix(name, "-OFL.txt"))
                ++license_count;
        }
        g_dir_close(license_dir);
    }
    ok = ok && g_file_test(shared_license, G_FILE_TEST_IS_REGULAR) &&
         license_count == 1;
    g_free(shared_license);
    ok = ok && saw_bold;
    if (ok) {
        GtvGeneratedFont *first = g_ptr_array_index(generated, 0);
        GtvGeneratedFont *renamed = gtv_font_builder_rename(first->path,
                                                             "Prompt Smoke",
                                                             &error);
        if (!renamed) {
            g_printerr("generated font rename failed: %s\n",
                       error ? error->message : "unknown error");
            g_clear_error(&error);
            ok = FALSE;
        } else {
            ok = g_strcmp0(renamed->family, "Prompt Smoke-VIQR") == 0;
            GtvGeneratedFont *check = gtv_font_builder_inspect(renamed->path, &error);
            ok = ok && check &&
                 g_strcmp0(check->family, renamed->family) == 0 &&
                 check->charset == 3;
            if (!check && error) {
                g_printerr("renamed font inspection failed: %s\n", error->message);
                g_clear_error(&error);
            }
            if (check)
                gtv_generated_font_free(check);
            gchar *renamed_license = g_build_filename(
                output_dir, "Prompt-Smoke-VIQR-OFL.txt", NULL);
            ok = ok && g_file_test(renamed_license, G_FILE_TEST_IS_REGULAR);
            if (!gtv_font_builder_remove_license_files(renamed->path, &error)) {
                g_printerr("generated license cleanup failed: %s\n", error->message);
                g_clear_error(&error);
                ok = FALSE;
            }
            ok = ok && !g_file_test(renamed_license, G_FILE_TEST_EXISTS);
            g_free(renamed_license);
            gtv_generated_font_free(renamed);
        }
    }
    g_ptr_array_unref(generated);
    remove_directory_contents(output_dir);
    gchar *all_output_dir = g_strdup_printf("%s-all", output_dir);
    if (ok) {
        GPtrArray *all_generated = gtv_font_builder_generate_family(source,
                                                                     all_output_dir,
                                                                     3, &error);
        ok = all_generated && all_generated->len == 18;
        if (!all_generated && error) {
            g_printerr("full-family generation failed: %s\n", error->message);
            g_clear_error(&error);
        } else if (all_generated) {
            g_ptr_array_unref(all_generated);
        } else if (ok) {
            ok = FALSE;
        }
    }
    remove_directory_contents(all_output_dir);
    g_free(all_output_dir);
    static const gchar *other_suffixes[] = {"TCVN3", "VNI"};
    for (guint i = 0; ok && i < G_N_ELEMENTS(other_suffixes); ++i) {
        gchar *charset_dir = g_strdup_printf("%s-%s", output_dir, other_suffixes[i]);
        GPtrArray *charset_fonts = gtv_font_builder_generate_variants(
            (const gchar *const *)selected, 2, charset_dir, (gint)i + 1, &error);
        if (!charset_fonts) {
            ok = charset_fonts == NULL && error != NULL &&
                 g_strrstr(error->message, "different glyphs") != NULL &&
                 !g_file_test(charset_dir, G_FILE_TEST_EXISTS);
            g_clear_error(&error);
        } else {
            ok = i == 1 && charset_fonts->len == 2;
            for (guint j = 0; ok && j < charset_fonts->len; ++j) {
                GtvGeneratedFont *font = g_ptr_array_index(charset_fonts, j);
                GtvGeneratedFont *check = gtv_font_builder_inspect(font->path, &error);
                gchar *expected_family = g_strdup_printf("Prompt-%s", other_suffixes[i]);
                ok = check && check->charset == (gint)i + 1 &&
                     g_strcmp0(check->family, expected_family) == 0;
                g_free(expected_family);
                if (!check && error) {
                    g_printerr("generated charset font inspection failed: %s\n",
                               error->message);
                    g_clear_error(&error);
                }
                if (check)
                    gtv_generated_font_free(check);
            }
            g_ptr_array_unref(charset_fonts);
        }
        remove_directory_contents(charset_dir);
        g_free(charset_dir);
    }
    g_free(selected[0]);
    g_free(selected[1]);
    if (!ok) {
        g_printerr("font-builder smoke test failed\n");
        return 1;
    }
    g_print("font-builder smoke test passed\n");
    return 0;
}
