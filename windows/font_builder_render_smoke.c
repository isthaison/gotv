#include "font_builder.h"

#include "engine.h"

#include <glib/gstdio.h>
#include <windows.h>
#include <usp10.h>
#include <wchar.h>
#include <string.h>

static void
put_le32(guint8 *destination, guint32 value)
{
    destination[0] = (guint8)value;
    destination[1] = (guint8)(value >> 8);
    destination[2] = (guint8)(value >> 16);
    destination[3] = (guint8)(value >> 24);
}

static gboolean
save_bitmap(const gchar *path, const BITMAPINFOHEADER *info, const guint8 *pixels,
            GError **error)
{
    guint32 pixel_size = (guint32)info->biSizeImage;
    guint8 header[14] = {'B', 'M'};
    put_le32(header + 2, 14 + sizeof(*info) + pixel_size);
    put_le32(header + 10, 14 + sizeof(*info));
    GByteArray *file = g_byte_array_sized_new(14 + sizeof(*info) + pixel_size);
    g_byte_array_append(file, header, sizeof(header));
    g_byte_array_append(file, (const guint8 *)info, sizeof(*info));
    g_byte_array_append(file, pixels, pixel_size);
    gboolean saved = g_file_set_contents(path, (const gchar *)file->data,
                                          file->len, error);
    g_byte_array_unref(file);
    return saved;
}

static gboolean
render_sample(const gchar *font_path, const gchar *family, const gchar *preview_path,
              const gchar *source_font_path, gint font_weight, GError **error)
{
    gchar *encoded = gtv_charset_convert_between_utf8("Sơn đầu bạc",
                                                       GTV_CHARSET_UNICODE,
                                                       GTV_CHARSET_VNI);
    if (!encoded) {
        g_set_error_literal(error, G_FILE_ERROR, G_FILE_ERROR_FAILED,
                            "Could not convert the Vietnamese sample to VNI.");
        return FALSE;
    }
    g_print("Converted VNI sample: %s\n", encoded);
    gunichar2 *text = g_utf8_to_utf16(encoded, -1, NULL, NULL, error);
    g_free(encoded);
    if (!text)
        return FALSE;

    gunichar2 *wide_path = g_utf8_to_utf16(font_path, -1, NULL, NULL, error);
    if (!wide_path) {
        g_free(text);
        return FALSE;
    }
    if (!AddFontResourceExW((LPCWSTR)wide_path, FR_PRIVATE, NULL)) {
        g_set_error(error, G_FILE_ERROR, G_FILE_ERROR_FAILED,
                    "Windows could not load generated font %s.", font_path);
        g_free(wide_path);
        g_free(text);
        return FALSE;
    }

    gboolean rendered = FALSE;
    gunichar2 *wide_source_path = source_font_path
        ? g_utf8_to_utf16(source_font_path, -1, NULL, NULL, error) : NULL;
    gunichar2 *source_text = source_font_path
        ? g_utf8_to_utf16("Sơn đầu bạc", -1, NULL, NULL, error) : NULL;
    if (source_font_path && (!wide_source_path || !source_text))
        goto cleanup_fonts;
    if (wide_source_path &&
        !AddFontResourceExW((LPCWSTR)wide_source_path, FR_PRIVATE, NULL)) {
        g_set_error(error, G_FILE_ERROR, G_FILE_ERROR_FAILED,
                    "Windows could not load source font %s.", source_font_path);
        goto cleanup_fonts;
    }

    const gint width = 720;
    const gint height = 140;
    BITMAPINFO info = {0};
    info.bmiHeader.biSize = sizeof(info.bmiHeader);
    info.bmiHeader.biWidth = width;
    info.bmiHeader.biHeight = -height;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;
    info.bmiHeader.biSizeImage = width * height * 4;

    HDC dc = CreateCompatibleDC(NULL);
    void *pixels = NULL;
    HBITMAP bitmap = dc ? CreateDIBSection(dc, &info, DIB_RGB_COLORS,
                                            &pixels, NULL, 0) : NULL;
    HFONT font = NULL;
    HGDIOBJ old_bitmap = NULL;
    HGDIOBJ old_font = NULL;
    if (!dc || !bitmap || !pixels) {
        g_set_error_literal(error, G_FILE_ERROR, G_FILE_ERROR_FAILED,
                            "Could not create the preview bitmap.");
        goto cleanup;
    }
    old_bitmap = SelectObject(dc, bitmap);
    gunichar2 *wide_family = g_utf8_to_utf16(family, -1, NULL, NULL, error);
    if (!wide_family)
        goto cleanup;
    font = CreateFontW(-56, 0, 0, 0, font_weight, FALSE, FALSE, FALSE,
                       DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                       CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE,
                       (LPCWSTR)wide_family);
    g_free(wide_family);
    if (!font) {
        g_set_error_literal(error, G_FILE_ERROR, G_FILE_ERROR_FAILED,
                            "Could not create the generated family preview font.");
        goto cleanup;
    }
    old_font = SelectObject(dc, font);
    RECT bounds = {0, 0, width, height};
    FillRect(dc, &bounds, (HBRUSH)GetStockObject(WHITE_BRUSH));
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, RGB(30, 30, 30));

    RECT text_bounds = {16, 20, width - 16, height - 12};
    int input_chars = (int)wcslen((const wchar_t *)text);
    SCRIPT_STRING_ANALYSIS analysis = NULL;
    HRESULT result = ScriptStringAnalyse(dc, text, input_chars,
        input_chars * 2 + 16, -1, SSA_GLYPHS | SSA_FALLBACK,
        text_bounds.right - text_bounds.left, NULL, NULL, NULL, NULL, NULL,
        &analysis);
    if (FAILED(result)) {
        g_set_error(error, G_FILE_ERROR, G_FILE_ERROR_FAILED,
                    "Uniscribe could not shape the converted VNI sample (0x%08lX).",
                    (gulong)result);
        goto cleanup;
    }
    SCRIPT_ITEM items[32];
    int item_count = 0;
    result = ScriptItemize((const WCHAR *)text, input_chars,
                           G_N_ELEMENTS(items) - 1, NULL, NULL,
                           items, &item_count);
    if (FAILED(result) || !item_count) {
        g_set_error(error, G_FILE_ERROR, G_FILE_ERROR_FAILED,
                    "Uniscribe could not itemize the VNI sample (0x%08lX).",
                    (gulong)result);
        ScriptStringFree(&analysis);
        goto cleanup;
    }
    WORD glyphs[64], log_clusters[64];
    SCRIPT_VISATTR visual_attributes[64];
    SCRIPT_CACHE cache = NULL;
    int glyph_count = 0;
    result = ScriptShape(dc, &cache, (const WCHAR *)text, input_chars,
                         G_N_ELEMENTS(glyphs), &items[0].a, glyphs,
                         log_clusters, visual_attributes, &glyph_count);
    ScriptFreeCache(&cache);
    if (FAILED(result)) {
        g_set_error(error, G_FILE_ERROR, G_FILE_ERROR_FAILED,
                    "Uniscribe could not produce glyphs (0x%08lX).",
                    (gulong)result);
        ScriptStringFree(&analysis);
        goto cleanup;
    }
    if (glyph_count != input_chars - 2) {
        g_set_error(error, G_FILE_ERROR, G_FILE_ERROR_FAILED,
                    "Expected two Vietnamese ligatures; Uniscribe produced %d glyphs for %d VNI characters.",
                    glyph_count, input_chars);
        ScriptStringFree(&analysis);
        goto cleanup;
    }
    if (source_font_path) {
        gchar *source_family = g_strdup(family);
        gchar *suffix = g_strrstr(source_family, "-VNI");
        if (suffix)
            *suffix = '\0';
        gunichar2 *wide_source_family = g_utf8_to_utf16(
            source_family, -1, NULL, NULL, error);
        g_free(source_family);
        HDC source_dc = CreateCompatibleDC(NULL);
        HFONT source_font = wide_source_family
            ? CreateFontW(-56, 0, 0, 0, font_weight, FALSE, FALSE, FALSE,
                          DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                          CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE,
                          (LPCWSTR)wide_source_family)
            : NULL;
        g_free(wide_source_family);
        if (!source_dc || !source_font) {
            if (source_font) DeleteObject(source_font);
            if (source_dc) DeleteDC(source_dc);
            g_set_error_literal(error, G_FILE_ERROR, G_FILE_ERROR_FAILED,
                                "Could not create the Unicode source font for glyph comparison.");
            ScriptStringFree(&analysis);
            goto cleanup;
        }
        HGDIOBJ old_source_font = SelectObject(source_dc, source_font);
        SCRIPT_ITEM source_items[32];
        int source_item_count = 0;
        int source_input_chars = (int)wcslen((const wchar_t *)source_text);
        result = ScriptItemize((const WCHAR *)source_text, source_input_chars,
                               G_N_ELEMENTS(source_items) - 1, NULL, NULL,
                               source_items, &source_item_count);
        WORD source_glyphs[64], source_clusters[64];
        SCRIPT_VISATTR source_attributes[64];
        SCRIPT_CACHE source_cache = NULL;
        int source_glyph_count = 0;
        if (SUCCEEDED(result) && source_item_count) {
            result = ScriptShape(source_dc, &source_cache,
                                 (const WCHAR *)source_text, source_input_chars,
                                 G_N_ELEMENTS(source_glyphs), &source_items[0].a,
                                 source_glyphs, source_clusters,
                                 source_attributes, &source_glyph_count);
        }
        ScriptFreeCache(&source_cache);
        SelectObject(source_dc, old_source_font);
        DeleteObject(source_font);
        DeleteDC(source_dc);
        if (FAILED(result) || !source_item_count ||
            source_glyph_count != glyph_count ||
            memcmp(source_glyphs, glyphs,
                   glyph_count * sizeof(source_glyphs[0])) != 0) {
            g_set_error_literal(error, G_FILE_ERROR, G_FILE_ERROR_FAILED,
                                "Prompt-VNI glyphs do not match the Unicode source font.");
            ScriptStringFree(&analysis);
            goto cleanup;
        }
    }
    g_print("Uniscribe shaped %d VNI characters into %d glyphs.\n",
            input_chars, glyph_count);
    result = ScriptStringOut(analysis, text_bounds.left, text_bounds.top,
        0, NULL, input_chars, input_chars, FALSE);
    ScriptStringFree(&analysis);
    if (FAILED(result)) {
        g_set_error(error, G_FILE_ERROR, G_FILE_ERROR_FAILED,
                    "Uniscribe could not draw the converted VNI sample (0x%08lX).",
                    (gulong)result);
        goto cleanup;
    }

    guint changed_pixels = 0;
    const guint8 *rgba = pixels;
    for (guint i = 0; i < (guint)width * height; ++i) {
        if (rgba[i * 4] < 245 || rgba[i * 4 + 1] < 245 || rgba[i * 4 + 2] < 245)
            ++changed_pixels;
    }
    if (changed_pixels < 100) {
        g_set_error(error, G_FILE_ERROR, G_FILE_ERROR_FAILED,
                    "The rendered sample has too few visible pixels (%u).",
                    changed_pixels);
        goto cleanup;
    }
    if (!save_bitmap(preview_path, &info.bmiHeader, pixels, error))
        goto cleanup;
    g_print("Rendered “Sơn đầu bạc” in %s to %s (%u ink pixels).\n",
            family, preview_path, changed_pixels);
    rendered = TRUE;

cleanup:
    if (old_font) SelectObject(dc, old_font);
    if (old_bitmap) SelectObject(dc, old_bitmap);
    if (font) DeleteObject(font);
    if (bitmap) DeleteObject(bitmap);
    if (dc) DeleteDC(dc);
cleanup_fonts:
    if (wide_source_path) {
        RemoveFontResourceExW((LPCWSTR)wide_source_path, FR_PRIVATE, NULL);
        g_free(wide_source_path);
    }
    g_free(source_text);
    if (!RemoveFontResourceExW((LPCWSTR)wide_path, FR_PRIVATE, NULL) && rendered) {
        g_set_error_literal(error, G_FILE_ERROR, G_FILE_ERROR_FAILED,
                            "Could not unload the generated private font after rendering.");
        rendered = FALSE;
    }
    g_free(wide_path);
    g_free(text);
    return rendered;
}

int
main(int argc, char **argv)
{
    if (argc != 4) {
        g_printerr("usage: %s <source-ttf|--render-existing> <output-directory|font-ttf> <preview-bmp>\n",
                   argv[0]);
        return 2;
    }
    if (g_strcmp0(argv[1], "--render-existing") == 0) {
        GError *error = NULL;
        GtvGeneratedFont *font = gtv_font_builder_inspect(argv[2], &error);
        if (!font) {
            g_printerr("Could not inspect generated font: %s\n",
                       error ? error->message : "unknown error");
            g_clear_error(&error);
            return 1;
        }
        gboolean valid = font->charset == GTV_CHARSET_VNI &&
                         g_strcmp0(font->family, "Prompt-VNI") == 0 &&
                         g_ascii_strcasecmp(font->style, "Regular") == 0;
        gboolean rendered = valid && render_sample(font->path, font->family,
                                                    argv[3], NULL,
                                                    FW_NORMAL, &error);
        if (!valid)
            g_printerr("The font is not the regular Prompt-VNI face.\n");
        if (!rendered) {
            g_printerr("Prompt-VNI render test failed: %s\n",
                       error ? error->message : "invalid generated family");
            g_clear_error(&error);
        }
        gtv_generated_font_free(font);
        return rendered ? 0 : 1;
    }
    gchar *bold_preview = g_strdup_printf("%s-bold.bmp", argv[3]);
    if (g_file_test(argv[3], G_FILE_TEST_EXISTS) ||
        g_file_test(bold_preview, G_FILE_TEST_EXISTS)) {
        g_printerr("preview paths must not already exist\n");
        g_free(bold_preview);
        return 2;
    }
    g_free(bold_preview);
    if (g_file_test(argv[2], G_FILE_TEST_EXISTS)) {
        if (!g_file_test(argv[2], G_FILE_TEST_IS_DIR)) {
            g_printerr("output path exists and is not a directory\n");
            return 2;
        }
        GError *directory_error = NULL;
        GDir *directory = g_dir_open(argv[2], 0, &directory_error);
        if (!directory) {
            g_printerr("could not inspect output directory: %s\n",
                       directory_error ? directory_error->message : "unknown error");
            g_clear_error(&directory_error);
            return 2;
        }
        gboolean has_entries = g_dir_read_name(directory) != NULL;
        g_dir_close(directory);
        if (has_entries) {
            g_printerr("output directory must be empty to avoid overwriting files\n");
            return 2;
        }
    }

    GError *error = NULL;
    GPtrArray *fonts = gtv_font_builder_generate_family(argv[1], argv[2],
                                                         GTV_CHARSET_VNI, &error);
    if (!fonts) {
        g_printerr("Prompt-VNI generation failed: %s\n",
                   error ? error->message : "unknown error");
        g_clear_error(&error);
        return 1;
    }
    if (!fonts->len) {
        g_printerr("Prompt-VNI generation returned no variants\n");
        g_ptr_array_unref(fonts);
        return 1;
    }

    GtvGeneratedFont *regular = NULL;
    GtvGeneratedFont *bold = NULL;
    for (guint i = 0; i < fonts->len; ++i) {
        GtvGeneratedFont *font = g_ptr_array_index(fonts, i);
        if (g_strcmp0(font->family, "Prompt-VNI") == 0 &&
            g_ascii_strcasecmp(font->style, "Regular") == 0) {
            regular = font;
        } else if (g_strcmp0(font->family, "Prompt-VNI") == 0 &&
                   g_ascii_strcasecmp(font->style, "Bold") == 0) {
            bold = font;
        }
    }
    gboolean ok = fonts->len == 18 && regular != NULL && bold != NULL;
    if (!ok) {
        g_printerr("Expected 18 Prompt-VNI styles and Regular/Bold faces; got %u.\n",
                   fonts->len);
    } else {
        gchar *source_dir = g_path_get_dirname(argv[1]);
        gchar *bold_source = g_build_filename(source_dir, "Prompt-Bold.ttf", NULL);
        g_free(source_dir);
        ok = render_sample(regular->path, regular->family, argv[3], argv[1],
                           FW_NORMAL, &error);
        if (!ok) {
            g_printerr("Prompt-VNI Regular render test failed: %s\n",
                       error ? error->message : "unknown error");
            g_clear_error(&error);
        }
        gchar *bold_preview = g_strdup_printf("%s-bold.bmp", argv[3]);
        if (ok)
            ok = render_sample(bold->path, bold->family, bold_preview,
                               bold_source, FW_BOLD, &error);
        if (!ok && error) {
            g_printerr("Prompt-VNI Bold render test failed: %s\n", error->message);
            g_clear_error(&error);
        }
        g_free(bold_source);
        g_free(bold_preview);
    }
    if (ok)
        g_print("Created and rendered %u Prompt-VNI font variants.\n", fonts->len);
    g_ptr_array_unref(fonts);
    return ok ? 0 : 1;
}
