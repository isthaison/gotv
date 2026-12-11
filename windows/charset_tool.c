#include "charset_tool.h"

#include "app.h"
#include "engine.h"
#include "font_builder.h"

#include <commdlg.h>
#include <dwmapi.h>
#include <shlobj.h>
#include <uxtheme.h>
#include <wchar.h>

enum {
    CTL_SOURCE_CHARSET = 2001,
    CTL_SOURCE_FONT = 2002,
    CTL_SOURCE_STATUS = 2003,
    CTL_TARGET_CHARSET = 2004,
    CTL_TARGET_FONT = 2005,
    CTL_TARGET_STATUS = 2006,
    CTL_INPUT = 2007,
    CTL_OUTPUT = 2008,
    CTL_CREATE_FONT = 2009,
    CTL_LIBRARY = 2010,
    CTL_CONVERT = 2011,
    CTL_SWAP = 2012,
    CTL_COPY = 2013,
    CTL_CLOSE = 2014,
    CTL_SOURCE_PILL = 2020,
    CTL_TARGET_PILL = 2024,
    CTL_SOURCE_LABEL = 2030,
    CTL_SOURCE_FONT_LABEL = 2031,
    CTL_INPUT_LABEL = 2032,
    CTL_OUTPUT_LABEL = 2033,
    CTL_TARGET_LABEL = 2034,
    CTL_TARGET_FONT_LABEL = 2035
};

typedef struct {
    COLORREF background, surface, selected, border, button, button_hover;
    COLORREF primary, secondary, muted, accent, accent_hover, accent_border;
    COLORREF caption;
    BOOL dark;
} CharsetPalette;

typedef struct {
    HWND window;
    HWND source_charset, source_font, source_status;
    HWND target_charset, target_font, target_status;
    HWND source_label, source_font_label, input_label, output_label;
    HWND target_label, target_font_label;
    HWND input, output;
    HWND source_pills[4], target_pills[4];
    HBRUSH background_brush, surface_brush;
    HFONT ui_font, input_font, output_font;
    GKeyFile *font_config;
    gchar *font_config_path;
    gchar *output_font_directory;
    CharsetPalette palette;
    GPtrArray *private_fonts;
    GHashTable *generated_families;
    GHashTable *missing_glyph_cache;
} CharsetTool;

static HWND s_tool_window;
static CharsetTool *s_tool;
static const gchar *s_charset_names[] = { "Unicode", "TCVN3 (ABC)", "VNI Windows", "VIQR" };
static const gchar *s_font_keys[] = { "unicode", "tcvn3", "vni", "viqr" };

static gunichar2 *wide(const gchar *text) {
    return g_utf8_to_utf16(text ? text : "", -1, NULL, NULL, NULL);
}

static gint scale_px(gint value, HWND hwnd) {
    typedef UINT (WINAPI *GetDpiForWindowFn)(HWND);
    static GetDpiForWindowFn get_dpi_for_window;
    static gboolean probed;
    if (!probed) {
        HMODULE user32 = GetModuleHandleW(L"user32.dll");
        if (user32) get_dpi_for_window = (GetDpiForWindowFn)(void *)GetProcAddress(user32, "GetDpiForWindow");
        probed = TRUE;
    }
    UINT dpi = get_dpi_for_window && hwnd ? get_dpi_for_window(hwnd) : 96;
    return MulDiv(value, dpi ? dpi : 96, 96);
}

static COLORREF rgb(guint r, guint g, guint b) {
    return RGB(r, g, b);
}

static CharsetPalette make_palette(BOOL dark) {
    if (dark) return (CharsetPalette) {
        .background = rgb(24,22,23), .surface = rgb(33,30,32),
        .selected = rgb(44,38,40), .border = rgb(50,45,48),
        .button = rgb(43,39,41), .button_hover = rgb(56,50,53),
        .primary = rgb(245,242,240), .secondary = rgb(172,163,160),
        .muted = rgb(126,117,114), .accent = rgb(211,47,47),
        .accent_hover = rgb(229,57,53), .accent_border = rgb(239,83,80),
        .caption = rgb(19,17,18), .dark = TRUE
    };
    return (CharsetPalette) {
        .background = rgb(250,247,242), .surface = rgb(255,255,255),
        .selected = rgb(254,226,226), .border = rgb(231,229,228),
        .button = rgb(245,245,244), .button_hover = rgb(231,229,228),
        .primary = rgb(43,35,32), .secondary = rgb(87,83,78),
        .muted = rgb(120,113,108), .accent = rgb(211,47,47),
        .accent_hover = rgb(183,28,28), .accent_border = rgb(229,57,53),
        .caption = rgb(243,239,232), .dark = FALSE
    };
}

static HWND create_control(HWND parent, const wchar_t *class_name,
                           const wchar_t *text, DWORD style, UINT_PTR id) {
    HWND control = CreateWindowExW(0, class_name, text,
        WS_CHILD | WS_VISIBLE | style, 0, 0, 10, 10, parent,
        (HMENU)id, GetModuleHandleW(NULL), NULL);
    if (control && s_tool->ui_font)
        SendMessageW(control, WM_SETFONT, (WPARAM)s_tool->ui_font, TRUE);
    return control;
}

static void set_window_theme(HWND hwnd, const CharsetPalette *palette) {
    DwmSetWindowAttribute(hwnd, 20, &palette->dark, sizeof(palette->dark));
    DwmSetWindowAttribute(hwnd, 33, &(DWORD){2}, sizeof(DWORD));
    DwmSetWindowAttribute(hwnd, 35, &palette->caption, sizeof(palette->caption));
    SetWindowTheme(hwnd, palette->dark ? L"DarkMode_Explorer" : NULL, NULL);
}

static BOOL CALLBACK add_font_choice(const LOGFONTW *font, const TEXTMETRICW *metrics,
                                     DWORD type, LPARAM data) {
    (void)metrics;
    (void)type;
    HWND combo = (HWND)data;
    if (SendMessageW(combo, CB_FINDSTRINGEXACT, (WPARAM)-1, (LPARAM)font->lfFaceName) != CB_ERR)
        return TRUE;
    SendMessageW(combo, CB_ADDSTRING, 0, (LPARAM)font->lfFaceName);
    return TRUE;
}

static void set_font_choices(HWND combo) {
    SendMessageW(combo, CB_RESETCONTENT, 0, 0);
    HDC dc = GetDC(s_tool->window);
    if (!dc) return;
    LOGFONTW query = {0};
    query.lfCharSet = DEFAULT_CHARSET;
    EnumFontFamiliesExW(dc, &query, add_font_choice, (LPARAM)combo, 0);
    ReleaseDC(s_tool->window, dc);
    SendMessageW(combo, CB_SETCURSEL, 0, 0);
}

static gchar *selected_font(HWND combo) {
    LRESULT index = SendMessageW(combo, CB_GETCURSEL, 0, 0);
    if (index == CB_ERR) return g_strdup("Segoe UI");
    LRESULT length = SendMessageW(combo, CB_GETLBTEXTLEN, index, 0);
    if (length <= 0) return g_strdup("Segoe UI");
    wchar_t *text = g_new0(wchar_t, (gsize)length + 1);
    SendMessageW(combo, CB_GETLBTEXT, index, (LPARAM)text);
    gchar *utf8 = g_utf16_to_utf8((gunichar2 *)text, length, NULL, NULL, NULL);
    g_free(text);
    return utf8 ? utf8 : g_strdup("Segoe UI");
}

static void select_charset_font(HWND combo, gint charset) {
    const gchar *saved = g_key_file_get_string(s_tool->font_config, "fonts",
                                                s_font_keys[charset], NULL);
    gunichar2 *name = wide(saved && *saved ? saved : "Segoe UI");
    LRESULT index = SendMessageW(combo, CB_FINDSTRINGEXACT, (WPARAM)-1, (LPARAM)name);
    g_free(name);
    if (index == CB_ERR)
        index = SendMessageW(combo, CB_FINDSTRINGEXACT, (WPARAM)-1, (LPARAM)L"Segoe UI");
    if (index == CB_ERR) index = 0;
    SendMessageW(combo, CB_SETCURSEL, index, 0);
}

static gboolean save_charset_font(HWND combo, gint charset, GError **error) {
    gchar *name = selected_font(combo);
    g_key_file_set_string(s_tool->font_config, "fonts", s_font_keys[charset], name);
    g_free(name);
    gsize length = 0;
    gchar *data = g_key_file_to_data(s_tool->font_config, &length, error);
    if (!data) return FALSE;
    gboolean saved = g_file_set_contents(s_tool->font_config_path, data, length, error);
    g_free(data);
    return saved;
}

static gboolean save_output_font_directory(const gchar *directory, GError **error) {
    g_key_file_set_string(s_tool->font_config, "fonts", "output_directory", directory);
    gsize length = 0;
    gchar *data = g_key_file_to_data(s_tool->font_config, &length, error);
    if (!data) return FALSE;
    gboolean saved = g_file_set_contents(s_tool->font_config_path, data, length, error);
    g_free(data);
    return saved;
}

static gchar *default_generated_font_directory(void) {
    gchar *config_dir = gtv_app_config_dir();
    if (!config_dir) return NULL;
    gchar *directory = g_build_filename(config_dir, "fonts", "generated", NULL);
    g_free(config_dir);
    return directory;
}

static gboolean load_font_settings(CharsetTool *tool, GError **error) {
    gchar *directory = gtv_app_config_dir();
    if (!directory) {
        g_set_error_literal(error, G_FILE_ERROR, G_FILE_ERROR_FAILED,
                            "Không xác định được thư mục cấu hình GoTV.");
        return FALSE;
    }
    tool->font_config_path = g_build_filename(directory, "charset-fonts.ini", NULL);
    g_free(directory);
    tool->font_config = g_key_file_new();
    if (g_file_test(tool->font_config_path, G_FILE_TEST_EXISTS) &&
        !g_key_file_load_from_file(tool->font_config, tool->font_config_path,
                                   G_KEY_FILE_KEEP_COMMENTS, error))
        return FALSE;
    tool->output_font_directory = g_key_file_get_string(tool->font_config,
        "fonts", "output_directory", NULL);
    if (!tool->output_font_directory ||
        !g_path_is_absolute(tool->output_font_directory) ||
        !g_file_test(tool->output_font_directory, G_FILE_TEST_IS_DIR)) {
        g_clear_pointer(&tool->output_font_directory, g_free);
        tool->output_font_directory = default_generated_font_directory();
    }
    if (!tool->output_font_directory) {
        g_set_error_literal(error, G_FILE_ERROR, G_FILE_ERROR_FAILED,
                            "Không xác định được thư mục font đầu ra GoTV.");
        return FALSE;
    }
    return TRUE;
}

static gchar *generated_font_directory(const CharsetTool *tool) {
    return g_strdup(tool->output_font_directory);
}

static gboolean load_generated_fonts(CharsetTool *tool, GError **error) {
    gchar *directory = generated_font_directory(tool);
    if (!directory) {
        g_set_error_literal(error, G_FILE_ERROR, G_FILE_ERROR_FAILED,
                            "Không xác định được thư mục font GoTV.");
        return FALSE;
    }
    GError *local = NULL;
    GDir *dir = g_dir_open(directory, 0, &local);
    if (!dir && local && local->code == G_FILE_ERROR_NOENT) {
        g_clear_error(&local);
        g_free(directory);
        return TRUE;
    }
    if (!dir) {
        g_propagate_prefixed_error(error, local, "Không đọc được thư viện font GoTV: ");
        g_free(directory);
        return FALSE;
    }

    GString *warnings = g_string_new(NULL);
    const gchar *name;
    while ((name = g_dir_read_name(dir))) {
        gchar *path = g_build_filename(directory, name, NULL);
        gchar *lower = g_ascii_strdown(name, -1);
        gboolean supported = g_str_has_suffix(lower, ".ttf") || g_str_has_suffix(lower, ".otf");
        g_free(lower);
        if (!supported || !g_file_test(path, G_FILE_TEST_IS_REGULAR)) {
            g_free(path);
            continue;
        }
        GError *inspect_error = NULL;
        GtvGeneratedFont *font = gtv_font_builder_inspect(path, &inspect_error);
        if (!font) {
            g_string_append_printf(warnings, "%s: %s\n", name,
                inspect_error ? inspect_error->message : "font không hợp lệ");
            g_clear_error(&inspect_error);
            g_free(path);
            continue;
        }
        if (font->charset < GTV_CHARSET_TCVN3 || font->charset > GTV_CHARSET_VIQR) {
            gtv_generated_font_free(font);
            g_free(path);
            continue;
        }
        gunichar2 *wide_path = wide(path);
        if (!AddFontResourceExW((LPCWSTR)wide_path, FR_PRIVATE, NULL)) {
            g_string_append_printf(warnings, "%s: GoTV không nạp được font.\n", name);
        } else {
            g_ptr_array_add(tool->private_fonts, g_strdup(path));
            gchar *key = g_ascii_strdown(font->family, -1);
            g_hash_table_replace(tool->generated_families, key,
                                 GINT_TO_POINTER(font->charset));
        }
        g_free(wide_path);
        gtv_generated_font_free(font);
        g_free(path);
    }
    g_dir_close(dir);
    g_free(directory);
    if (warnings->len) {
        g_set_error_literal(error, G_FILE_ERROR, G_FILE_ERROR_FAILED, warnings->str);
        g_string_free(warnings, TRUE);
        return FALSE;
    }
    g_string_free(warnings, TRUE);
    return TRUE;
}

static GPtrArray *choose_font_files(HWND owner, GError **error) {
    static const wchar_t filter[] = L"Font files (*.ttf;*.otf)\0*.ttf;*.otf\0\0";
    gunichar2 *title = wide("Chọn các biến thể font cùng family");
    gunichar2 *buffer = g_new0(gunichar2, 32768);
    OPENFILENAMEW dialog = {0};
    dialog.lStructSize = sizeof(dialog);
    dialog.hwndOwner = owner;
    dialog.lpstrFilter = filter;
    dialog.lpstrFile = (LPWSTR)buffer;
    dialog.nMaxFile = 32768;
    dialog.lpstrTitle = (LPCWSTR)title;
    dialog.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR |
                   OFN_ALLOWMULTISELECT | OFN_EXPLORER;
    if (!GetOpenFileNameW(&dialog)) {
        DWORD code = CommDlgExtendedError();
        if (code)
            g_set_error(error, G_FILE_ERROR, G_FILE_ERROR_FAILED,
                        "Không mở được hộp thoại chọn font (mã lỗi %lu).",
                        (gulong)code);
        g_free(buffer);
        g_free(title);
        return NULL;
    }

    GPtrArray *paths = g_ptr_array_new_with_free_func(g_free);
    gsize first_length = wcsnlen((const wchar_t *)buffer, 32768);
    if (!first_length || first_length == 32768) {
        g_set_error_literal(error, G_FILE_ERROR, G_FILE_ERROR_INVAL,
                            "Hộp thoại không trả về đường dẫn font hợp lệ.");
        g_ptr_array_unref(paths);
        paths = NULL;
        goto done;
    }
    if (first_length + 1 >= 32768 || buffer[first_length + 1] == 0) {
        gchar *path = g_utf16_to_utf8(buffer, first_length, NULL, NULL, NULL);
        if (!path) {
            g_set_error_literal(error, G_FILE_ERROR, G_FILE_ERROR_INVAL,
                                "Đường dẫn font không hợp lệ.");
            g_ptr_array_unref(paths);
            paths = NULL;
        } else {
            g_ptr_array_add(paths, path);
        }
    } else {
        gchar *directory = g_utf16_to_utf8(buffer, first_length, NULL, NULL, NULL);
        if (!directory) {
            g_set_error_literal(error, G_FILE_ERROR, G_FILE_ERROR_INVAL,
                                "Thư mục font không hợp lệ.");
            g_ptr_array_unref(paths);
            paths = NULL;
            goto done;
        }
        gsize offset = first_length + 1;
        while (offset < 32768 && buffer[offset]) {
            gsize name_length = wcsnlen((const wchar_t *)buffer + offset, 32768 - offset);
            if (!name_length || offset + name_length >= 32768) {
                g_set_error_literal(error, G_FILE_ERROR, G_FILE_ERROR_INVAL,
                                    "Danh sách font được chọn bị cắt cụt.");
                g_ptr_array_unref(paths);
                paths = NULL;
                break;
            }
            gchar *name = g_utf16_to_utf8(buffer + offset, name_length, NULL, NULL, NULL);
            if (!name) {
                g_set_error_literal(error, G_FILE_ERROR, G_FILE_ERROR_INVAL,
                                    "Tên file font không hợp lệ.");
                g_ptr_array_unref(paths);
                paths = NULL;
                break;
            }
            g_ptr_array_add(paths, g_build_filename(directory, name, NULL));
            g_free(name);
            offset += name_length + 1;
        }
        g_free(directory);
    }
done:
    g_free(buffer);
    g_free(title);
    return paths;
}

static int CALLBACK output_folder_callback(HWND dialog, UINT message,
                                           LPARAM parameter, LPARAM data) {
    if (message == BFFM_INITIALIZED && data)
        SendMessageW(dialog, BFFM_SETSELECTIONW, TRUE, data);
    return 0;
}

static gchar *choose_output_font_directory(HWND owner, const gchar *initial,
                                           GError **error) {
    gunichar2 *title = wide("Chọn thư mục lưu các font được tạo");
    gunichar2 *initial_wide = initial ? wide(initial) : NULL;
    BROWSEINFOW browse = {0};
    browse.hwndOwner = owner;
    browse.lpszTitle = (LPCWSTR)title;
    browse.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE | BIF_EDITBOX;
    browse.lpfn = output_folder_callback;
    browse.lParam = (LPARAM)initial_wide;
    PIDLIST_ABSOLUTE folder = SHBrowseForFolderW(&browse);
    g_free(initial_wide);
    g_free(title);
    if (!folder)
        return NULL;

    gunichar2 *path = g_new0(gunichar2, 32768);
    gchar *directory = NULL;
    if (SHGetPathFromIDListW(folder, (LPWSTR)path)) {
        directory = g_utf16_to_utf8(path, -1, NULL, NULL, error);
        if (directory && !g_path_is_absolute(directory)) {
            g_set_error_literal(error, G_FILE_ERROR, G_FILE_ERROR_INVAL,
                                "Thư mục font đầu ra phải là đường dẫn tuyệt đối.");
            g_clear_pointer(&directory, g_free);
        }
    } else {
        g_set_error_literal(error, G_FILE_ERROR, G_FILE_ERROR_INVAL,
                            "Không đọc được đường dẫn thư mục font đã chọn.");
    }
    g_free(path);
    CoTaskMemFree(folder);
    return directory;
}

static void update_preview_fonts(CharsetTool *tool) {
    gchar *source_name = selected_font(tool->source_font);
    gchar *target_name = selected_font(tool->target_font);
    gunichar2 *source_face = wide(source_name);
    gunichar2 *target_face = wide(target_name);
    HFONT source = CreateFontW(-scale_px(16, tool->window), 0, 0, 0, FW_NORMAL,
        FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
        CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, (wchar_t *)source_face);
    HFONT target = CreateFontW(-scale_px(16, tool->window), 0, 0, 0, FW_NORMAL,
        FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
        CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, (wchar_t *)target_face);
    g_free(source_name);
    g_free(target_name);
    g_free(source_face);
    g_free(target_face);
    if (source) {
        HFONT old = tool->input_font;
        tool->input_font = source;
        SendMessageW(tool->input, WM_SETFONT, (WPARAM)source, TRUE);
        if (old) DeleteObject(old);
    }
    if (target) {
        HFONT old = tool->output_font;
        tool->output_font = target;
        SendMessageW(tool->output, WM_SETFONT, (WPARAM)target, TRUE);
        if (old) DeleteObject(old);
    }
}

static void show_tool_error(HWND hwnd, const gchar *message) {
    gunichar2 *text = wide(message);
    MessageBoxW(hwnd, (LPCWSTR)text, L"GoTV", MB_OK | MB_ICONERROR);
    g_free(text);
}

static void create_font_family(HWND hwnd) {
    GError *error = NULL;
    GPtrArray *source_paths = choose_font_files(hwnd, &error);
    if (!source_paths) {
        if (error) {
            show_tool_error(hwnd, error->message);
            g_clear_error(&error);
        }
        return;
    }
    if (source_paths->len == 0) {
        g_ptr_array_unref(source_paths);
        show_tool_error(hwnd, "Chọn ít nhất một file font TTF hoặc OTF.");
        return;
    }

    gint charset = (gint)SendMessageW(s_tool->target_charset, CB_GETCURSEL, 0, 0);
    if (charset <= GTV_CHARSET_UNICODE || charset > GTV_CHARSET_VIQR) {
        show_tool_error(hwnd, "Chọn bảng mã đích TCVN3, VNI Windows hoặc VIQR trước khi tạo font.");
        g_ptr_array_unref(source_paths);
        return;
    }

    gchar *output_dir = choose_output_font_directory(
        hwnd, s_tool->output_font_directory, &error);
    if (!output_dir) {
        if (error) {
            show_tool_error(hwnd, error->message);
            g_clear_error(&error);
        }
        g_ptr_array_unref(source_paths);
        return;
    }
    if (!save_output_font_directory(output_dir, &error)) {
        show_tool_error(hwnd, error ? error->message :
                        "Không lưu được thư mục font đầu ra.");
        g_clear_error(&error);
        g_free(output_dir);
        g_ptr_array_unref(source_paths);
        return;
    }
    g_free(s_tool->output_font_directory);
    s_tool->output_font_directory = g_strdup(output_dir);
    const gchar **paths = g_new(const gchar *, source_paths->len);
    for (guint i = 0; i < source_paths->len; ++i)
        paths[i] = g_ptr_array_index(source_paths, i);
    GPtrArray *generated = gtv_font_builder_generate_variants(
        paths, source_paths->len, output_dir, charset, &error);
    g_free(paths);
    g_ptr_array_unref(source_paths);
    if (!generated) {
        show_tool_error(hwnd, error ? error->message : "Không tạo được các biến thể font.");
        g_clear_error(&error);
        g_free(output_dir);
        return;
    }

    guint loaded = 0;
    for (guint i = 0; i < generated->len; ++i) {
        GtvGeneratedFont *font = g_ptr_array_index(generated, i);
        gunichar2 *path = wide(font->path);
        if (!AddFontResourceExW((LPCWSTR)path, FR_PRIVATE, NULL)) {
            g_free(path);
            for (guint j = 0; j < loaded; ++j) {
                GtvGeneratedFont *prior = g_ptr_array_index(generated, j);
                gunichar2 *prior_path = wide(prior->path);
                RemoveFontResourceExW((LPCWSTR)prior_path, FR_PRIVATE, NULL);
                g_free(prior_path);
                g_ptr_array_set_size(s_tool->private_fonts, s_tool->private_fonts->len - 1);
            }
            gchar *message = g_strdup_printf(
                "Đã tạo %u/%u biến thể tại %s nhưng GoTV không nạp được font:\n%s",
                loaded, generated->len, output_dir, font->path);
            show_tool_error(hwnd, message);
            g_free(message);
            g_ptr_array_unref(generated);
            g_free(output_dir);
            return;
        }
        g_free(path);
        g_ptr_array_add(s_tool->private_fonts, g_strdup(font->path));
        gchar *key = g_ascii_strdown(font->family, -1);
        g_hash_table_replace(s_tool->generated_families, key, GINT_TO_POINTER(charset));
        ++loaded;
    }

    set_font_choices(s_tool->source_font);
    set_font_choices(s_tool->target_font);
    select_charset_font(s_tool->source_font,
        (gint)SendMessageW(s_tool->source_charset, CB_GETCURSEL, 0, 0));
    gunichar2 *family = wide(((GtvGeneratedFont *)g_ptr_array_index(generated, 0))->family);
    LRESULT family_index = SendMessageW(s_tool->target_font, CB_FINDSTRINGEXACT,
                                        (WPARAM)-1, (LPARAM)family);
    if (family_index != CB_ERR)
        SendMessageW(s_tool->target_font, CB_SETCURSEL, family_index, 0);
    g_free(family);
    GtvGeneratedFont *first = g_ptr_array_index(generated, 0);
    if (!save_charset_font(s_tool->target_font, charset, &error)) {
        show_tool_error(hwnd, error ? error->message :
                        "Không lưu được font đích đã tạo.");
        g_clear_error(&error);
    }
    update_preview_fonts(s_tool);

    gchar *status = g_strdup_printf("Đã tạo %u biến thể trong family %s.",
                                     generated->len, first->family);
    gunichar2 *status_wide = wide(status);
    SetWindowTextW(s_tool->target_status, (LPCWSTR)status_wide);
    g_free(status_wide);
    g_free(status);
    g_ptr_array_unref(generated);
    g_free(output_dir);
}

static void create_controls(HWND hwnd) {
    static const struct { UINT id; const wchar_t *text; } labels[] = {
        { CTL_SOURCE_LABEL, L"Bảng mã nguồn" },
        { CTL_SOURCE_FONT_LABEL, L"Font nguồn" },
        { CTL_INPUT_LABEL, L"Văn bản nguồn" },
        { CTL_OUTPUT_LABEL, L"Kết quả" },
        { CTL_TARGET_LABEL, L"Bảng mã đích" },
        { CTL_TARGET_FONT_LABEL, L"Font đích" }
    };
    for (guint i = 0; i < G_N_ELEMENTS(labels); i++) {
        HWND label = create_control(hwnd, L"STATIC", labels[i].text, SS_LEFT, labels[i].id);
        switch (labels[i].id) {
        case CTL_SOURCE_LABEL: s_tool->source_label = label; break;
        case CTL_SOURCE_FONT_LABEL: s_tool->source_font_label = label; break;
        case CTL_INPUT_LABEL: s_tool->input_label = label; break;
        case CTL_OUTPUT_LABEL: s_tool->output_label = label; break;
        case CTL_TARGET_LABEL: s_tool->target_label = label; break;
        case CTL_TARGET_FONT_LABEL: s_tool->target_font_label = label; break;
        }
    }

    s_tool->source_charset = create_control(hwnd, L"COMBOBOX", L"",
        CBS_DROPDOWNLIST | CBS_OWNERDRAWFIXED | CBS_HASSTRINGS | WS_VSCROLL, CTL_SOURCE_CHARSET);
    s_tool->target_charset = create_control(hwnd, L"COMBOBOX", L"",
        CBS_DROPDOWNLIST | CBS_OWNERDRAWFIXED | CBS_HASSTRINGS | WS_VSCROLL, CTL_TARGET_CHARSET);
    s_tool->source_font = create_control(hwnd, L"COMBOBOX", L"",
        CBS_DROPDOWNLIST | CBS_OWNERDRAWFIXED | CBS_HASSTRINGS | WS_VSCROLL, CTL_SOURCE_FONT);
    s_tool->target_font = create_control(hwnd, L"COMBOBOX", L"",
        CBS_DROPDOWNLIST | CBS_OWNERDRAWFIXED | CBS_HASSTRINGS | WS_VSCROLL, CTL_TARGET_FONT);
    s_tool->source_status = create_control(hwnd, L"STATIC", L"", SS_LEFT, CTL_SOURCE_STATUS);
    s_tool->target_status = create_control(hwnd, L"STATIC", L"", SS_LEFT, CTL_TARGET_STATUS);
    s_tool->input = create_control(hwnd, L"EDIT", L"",
        ES_MULTILINE | ES_AUTOVSCROLL | ES_WANTRETURN | ES_NOHIDESEL | WS_VSCROLL, CTL_INPUT);
    s_tool->output = create_control(hwnd, L"EDIT", L"",
        ES_MULTILINE | ES_AUTOVSCROLL | ES_READONLY | WS_VSCROLL, CTL_OUTPUT);
    set_window_theme(s_tool->source_font, &s_tool->palette);
    set_window_theme(s_tool->target_font, &s_tool->palette);

    for (guint i = 0; i < G_N_ELEMENTS(s_charset_names); i++) {
        gunichar2 *label = wide(s_charset_names[i]);
        s_tool->source_pills[i] = create_control(hwnd, L"BUTTON", (wchar_t *)label,
            BS_OWNERDRAW, CTL_SOURCE_PILL + i);
        s_tool->target_pills[i] = create_control(hwnd, L"BUTTON", (wchar_t *)label,
            BS_OWNERDRAW, CTL_TARGET_PILL + i);
        SendMessageW(s_tool->source_charset, CB_ADDSTRING, 0, (LPARAM)label);
        SendMessageW(s_tool->target_charset, CB_ADDSTRING, 0, (LPARAM)label);
        g_free(label);
    }
    SendMessageW(s_tool->source_charset, CB_SETCURSEL, GTV_CHARSET_UNICODE, 0);
    SendMessageW(s_tool->target_charset, CB_SETCURSEL, GTV_CHARSET_TCVN3, 0);
    ShowWindow(s_tool->source_charset, SW_HIDE);
    ShowWindow(s_tool->target_charset, SW_HIDE);

    static const struct { UINT id; const wchar_t *text; } buttons[] = {
        { CTL_CREATE_FONT, L"Tạo font" }, { CTL_LIBRARY, L"Thư viện" },
        { CTL_CONVERT, L"Chuyển đổi" }, { CTL_SWAP, L"Đổi chiều" },
        { CTL_COPY, L"Sao chép" }, { CTL_CLOSE, L"Đóng" }
    };
    for (guint i = 0; i < G_N_ELEMENTS(buttons); i++)
        create_control(hwnd, L"BUTTON", buttons[i].text, BS_OWNERDRAW, buttons[i].id);

    set_font_choices(s_tool->source_font);
    set_font_choices(s_tool->target_font);
    select_charset_font(s_tool->source_font, GTV_CHARSET_UNICODE);
    select_charset_font(s_tool->target_font, GTV_CHARSET_TCVN3);
    update_preview_fonts(s_tool);
}

static void update_layout(HWND hwnd) {
    RECT r;
    GetClientRect(hwnd, &r);
    gint w = r.right, h = r.bottom, pad = scale_px(18, hwnd), gap = scale_px(8, hwnd);
    gint label_h = scale_px(20, hwnd);
    gint control_h = scale_px(32, hwnd), status_h = scale_px(18, hwnd);
    gint button_h = scale_px(34, hwnd), button_y = h - pad - button_h;
    gint output_h = scale_px(160, hwnd), output_y = button_y - gap - output_h;
    gint input_y = scale_px(194, hwnd);
    gint source_y = scale_px(8, hwnd), target_y = scale_px(100, hwnd);
    gint half = (w - pad * 2 - gap) / 2;
    gint left = pad, right = left + half + gap;

    MoveWindow(s_tool->source_label, left, source_y + scale_px(4, hwnd), half, label_h, TRUE);
    MoveWindow(s_tool->source_font_label, right, source_y + scale_px(4, hwnd), half, label_h, TRUE);
    MoveWindow(s_tool->target_label, left, target_y + scale_px(4, hwnd), half, label_h, TRUE);
    MoveWindow(s_tool->target_font_label, right, target_y + scale_px(4, hwnd), half, label_h, TRUE);
    for (gint i = 0; i < 4; i++) {
        gint x = left + i * (half / 4);
        MoveWindow(s_tool->source_pills[i], x, source_y + scale_px(28, hwnd),
                   half / 4 - scale_px(4, hwnd), control_h, TRUE);
        x = left + i * (half / 4);
        MoveWindow(s_tool->target_pills[i], x, target_y + scale_px(28, hwnd),
                   half / 4 - scale_px(4, hwnd), control_h, TRUE);
    }
    MoveWindow(s_tool->source_charset, left, source_y + scale_px(28, hwnd), half, control_h, TRUE);
    MoveWindow(s_tool->source_font, right, source_y + scale_px(28, hwnd), half, control_h, TRUE);
    MoveWindow(s_tool->target_charset, left, target_y + scale_px(28, hwnd), half, control_h, TRUE);
    MoveWindow(s_tool->target_font, right, target_y + scale_px(28, hwnd), half, control_h, TRUE);
    MoveWindow(s_tool->source_status, left, source_y + scale_px(62, hwnd), w - pad * 2, status_h, TRUE);
    MoveWindow(s_tool->target_status, left, target_y + scale_px(62, hwnd), w - pad * 2, status_h, TRUE);
    MoveWindow(s_tool->input_label, left, input_y, w - pad * 2, label_h, TRUE);
    MoveWindow(s_tool->input, left, input_y + label_h, w - pad * 2, output_y - gap - input_y - label_h, TRUE);
    MoveWindow(s_tool->output_label, left, output_y, w - pad * 2, label_h, TRUE);
    MoveWindow(s_tool->output, left, output_y + label_h, w - pad * 2, output_h - label_h, TRUE);

    HWND buttons[] = { GetDlgItem(hwnd, CTL_CREATE_FONT), GetDlgItem(hwnd, CTL_LIBRARY),
        GetDlgItem(hwnd, CTL_CONVERT), GetDlgItem(hwnd, CTL_SWAP),
        GetDlgItem(hwnd, CTL_COPY), GetDlgItem(hwnd, CTL_CLOSE) };
    gint bw = (w - pad * 2 - gap * 5) / 6;
    for (gint i = 0; i < 6; i++)
        MoveWindow(buttons[i], pad + i * (bw + gap), button_y, bw, button_h, TRUE);
}

static void draw_card(HDC dc, RECT rect, const CharsetPalette *p, HWND hwnd) {
    HBRUSH brush = CreateSolidBrush(p->surface);
    HPEN pen = CreatePen(PS_SOLID, scale_px(1, hwnd), p->border);
    HGDIOBJ old_brush = SelectObject(dc, brush), old_pen = SelectObject(dc, pen);
    gint r = scale_px(20, hwnd);
    RoundRect(dc, rect.left, rect.top, rect.right, rect.bottom, r, r);
    SelectObject(dc, old_pen); SelectObject(dc, old_brush);
    DeleteObject(pen); DeleteObject(brush);
}

static BOOL draw_button(const DRAWITEMSTRUCT *item, const CharsetPalette *p) {
    if (item->CtlType == ODT_COMBOBOX) {
        HBRUSH brush = CreateSolidBrush(p->surface);
        FillRect(item->hDC, &item->rcItem, brush);
        DeleteObject(brush);
        if (item->itemID != (UINT)-1) {
            wchar_t text[256] = {0};
            SendMessageW(item->hwndItem, CB_GETLBTEXT, item->itemID, (LPARAM)text);
            SetBkMode(item->hDC, TRANSPARENT);
            SetTextColor(item->hDC, p->primary);
            RECT bounds = item->rcItem;
            bounds.left += scale_px(8, item->hwndItem);
            DrawTextW(item->hDC, text, -1, &bounds, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
            if (item->itemState & ODS_FOCUS) DrawFocusRect(item->hDC, &item->rcItem);
        }
        return TRUE;
    }
    if (item->CtlType != ODT_BUTTON) return FALSE;
    UINT id = item->CtlID;
    BOOL active = id == CTL_CONVERT;
    if (id >= CTL_SOURCE_PILL && id < CTL_SOURCE_PILL + 4)
        active = (id - CTL_SOURCE_PILL) == (UINT)SendMessageW(s_tool->source_charset, CB_GETCURSEL, 0, 0);
    if (id >= CTL_TARGET_PILL && id < CTL_TARGET_PILL + 4)
        active = (id - CTL_TARGET_PILL) == (UINT)SendMessageW(s_tool->target_charset, CB_GETCURSEL, 0, 0);
    BOOL selected = (item->itemState & ODS_SELECTED) != 0;
    COLORREF bg = active ? (selected ? p->accent_hover : p->accent)
                         : (selected ? p->button_hover : p->button);
    HBRUSH brush = CreateSolidBrush(bg);
    HPEN pen = CreatePen(PS_SOLID, 1, active ? p->accent_border : p->border);
    HGDIOBJ ob = SelectObject(item->hDC, brush), op = SelectObject(item->hDC, pen);
    gint corner = scale_px(12, item->hwndItem);
    RoundRect(item->hDC, item->rcItem.left, item->rcItem.top, item->rcItem.right,
              item->rcItem.bottom, corner, corner);
    SetBkMode(item->hDC, TRANSPARENT);
    SetTextColor(item->hDC, active ? RGB(255,255,255) : p->primary);
    HFONT font = (HFONT)SendMessageW(item->hwndItem, WM_GETFONT, 0, 0);
    HGDIOBJ of = font ? SelectObject(item->hDC, font) : NULL;
    wchar_t text[256] = {0};
    GetWindowTextW(item->hwndItem, text, G_N_ELEMENTS(text));
    RECT bounds = item->rcItem;
    DrawTextW(item->hDC, text, -1, &bounds, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    if (of) SelectObject(item->hDC, of);
    SelectObject(item->hDC, op); SelectObject(item->hDC, ob);
    DeleteObject(pen); DeleteObject(brush);
    return TRUE;
}

static LRESULT CALLBACK charset_tool_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    CharsetTool *s = s_tool;
    if (msg == WM_CREATE) {
        s->window = hwnd;
        s->palette = make_palette(g_app.config.ui_theme != GTV_THEME_LIGHT);
        s->background_brush = CreateSolidBrush(s->palette.background);
        s->surface_brush = CreateSolidBrush(s->palette.surface);
        s->ui_font = CreateFontW(-scale_px(13, hwnd), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
            DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
            DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");
        set_window_theme(hwnd, &s->palette);
        GError *error = NULL;
        if (!load_generated_fonts(s, &error)) {
            show_tool_error(hwnd, error ? error->message : "Không nạp được font đã tạo.");
            g_clear_error(&error);
        }
        create_controls(hwnd);
        update_layout(hwnd);
        return 0;
    }
    if (!s || s->window != hwnd) return DefWindowProcW(hwnd, msg, wp, lp);
    switch (msg) {
    case WM_ERASEBKGND: {
        RECT r; GetClientRect(hwnd, &r);
        FillRect((HDC)wp, &r, s->background_brush);
        draw_card((HDC)wp, (RECT){scale_px(18, hwnd),scale_px(8, hwnd),r.right-scale_px(18, hwnd),scale_px(94, hwnd)}, &s->palette, hwnd);
        draw_card((HDC)wp, (RECT){scale_px(18, hwnd),scale_px(100, hwnd),r.right-scale_px(18, hwnd),scale_px(186, hwnd)}, &s->palette, hwnd);
        return 1;
    }
    case WM_SIZE: update_layout(hwnd); return 0;
    case WM_CTLCOLORSTATIC:
        SetBkMode((HDC)wp, TRANSPARENT);
        SetTextColor((HDC)wp, s->palette.primary);
        return (LRESULT)s->background_brush;
    case WM_CTLCOLOREDIT:
    case WM_CTLCOLORLISTBOX:
        SetBkColor((HDC)wp, s->palette.surface);
        SetTextColor((HDC)wp, s->palette.primary);
        return (LRESULT)s->surface_brush;
    case WM_DRAWITEM:
        if (draw_button((DRAWITEMSTRUCT *)lp, &s->palette)) return TRUE;
        return DefWindowProcW(hwnd, msg, wp, lp);
    case WM_COMMAND: {
        UINT id = LOWORD(wp);
        UINT notification = HIWORD(wp);
        if (notification == CBN_SELCHANGE) {
            if ((HWND)lp == s->source_charset || (HWND)lp == s->target_charset) {
                HWND font_combo = (HWND)lp == s->source_charset ? s->source_font : s->target_font;
                select_charset_font(font_combo,
                    (gint)SendMessageW((HWND)lp, CB_GETCURSEL, 0, 0));
                update_preview_fonts(s);
                InvalidateRect(hwnd, NULL, FALSE);
            } else if ((HWND)lp == s->source_font || (HWND)lp == s->target_font) {
                HWND charset_combo = (HWND)lp == s->source_font ? s->source_charset : s->target_charset;
                gint charset = (gint)SendMessageW(charset_combo, CB_GETCURSEL, 0, 0);
                GError *error = NULL;
                if (!save_charset_font((HWND)lp, charset, &error)) {
                    gchar *message = g_strdup_printf("Không lưu được font đã chọn: %s",
                                                     error ? error->message : "lỗi không xác định");
                    gunichar2 *text = wide(message);
                    MessageBoxW(hwnd, (wchar_t *)text, L"GoTV", MB_OK | MB_ICONERROR);
                    g_free(text);
                    g_free(message);
                    g_clear_error(&error);
                }
                update_preview_fonts(s);
            }
            return 0;
        }
        if (id >= CTL_SOURCE_PILL && id < CTL_SOURCE_PILL + 4) {
            SendMessageW(s->source_charset, CB_SETCURSEL, id - CTL_SOURCE_PILL, 0);
            select_charset_font(s->source_font, (gint)(id - CTL_SOURCE_PILL));
            update_preview_fonts(s);
            InvalidateRect(hwnd, NULL, FALSE);
        } else if (id >= CTL_TARGET_PILL && id < CTL_TARGET_PILL + 4) {
            SendMessageW(s->target_charset, CB_SETCURSEL, id - CTL_TARGET_PILL, 0);
            select_charset_font(s->target_font, (gint)(id - CTL_TARGET_PILL));
            update_preview_fonts(s);
            InvalidateRect(hwnd, NULL, FALSE);
        } else if (id == CTL_CONVERT) {
            gint from = (gint)SendMessageW(s->source_charset, CB_GETCURSEL, 0, 0);
            gint to = (gint)SendMessageW(s->target_charset, CB_GETCURSEL, 0, 0);
            gint length = GetWindowTextLengthW(s->input);
            wchar_t *input = g_new0(wchar_t, (gsize)length + 1);
            GetWindowTextW(s->input, input, length + 1);
            gchar *utf8 = g_utf16_to_utf8((gunichar2 *)input, length, NULL, NULL, NULL);
            g_free(input);
            if (!utf8) {
                MessageBoxW(hwnd, L"Văn bản nguồn không hợp lệ.", L"GoTV", MB_OK | MB_ICONERROR);
                return 0;
            }
            gchar *converted = gtv_charset_convert_between_utf8(utf8, from, to);
            g_free(utf8);
            if (!converted) {
                MessageBoxW(hwnd, L"Không thể chuyển đổi văn bản.", L"GoTV", MB_OK | MB_ICONERROR);
                return 0;
            }
            gunichar2 *result = g_utf8_to_utf16(converted, -1, NULL, NULL, NULL);
            g_free(converted);
            if (!result) {
                MessageBoxW(hwnd, L"Kết quả chuyển đổi không hợp lệ.", L"GoTV", MB_OK | MB_ICONERROR);
                return 0;
            }
            SetWindowTextW(s->output, (wchar_t *)result);
            g_free(result);
            return 0;
        } else if (id == CTL_SWAP) {
            LRESULT from = SendMessageW(s->source_charset, CB_GETCURSEL, 0, 0);
            LRESULT to = SendMessageW(s->target_charset, CB_GETCURSEL, 0, 0);
            SendMessageW(s->source_charset, CB_SETCURSEL, to, 0);
            SendMessageW(s->target_charset, CB_SETCURSEL, from, 0);
            gint in_len = GetWindowTextLengthW(s->input), out_len = GetWindowTextLengthW(s->output);
            wchar_t *in_text = g_new0(wchar_t, (gsize)in_len + 1);
            wchar_t *out_text = g_new0(wchar_t, (gsize)out_len + 1);
            GetWindowTextW(s->input, in_text, in_len + 1);
            GetWindowTextW(s->output, out_text, out_len + 1);
            SetWindowTextW(s->input, out_text);
            SetWindowTextW(s->output, in_text);
            g_free(in_text);
            g_free(out_text);
            InvalidateRect(hwnd, NULL, FALSE);
            return 0;
        } else if (id == CTL_CLOSE) {
            DestroyWindow(hwnd);
            return 0;
        } else if (id == CTL_COPY) {
            gint length = GetWindowTextLengthW(s->output);
            if (length > 0) {
                HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE, ((SIZE_T)length + 1) * sizeof(wchar_t));
                if (!memory) return 0;
                wchar_t *data = GlobalLock(memory);
                if (!data) { GlobalFree(memory); return 0; }
                GetWindowTextW(s->output, data, length + 1);
                GlobalUnlock(memory);
                if (OpenClipboard(hwnd)) {
                    EmptyClipboard();
                    if (!SetClipboardData(CF_UNICODETEXT, memory)) GlobalFree(memory);
                    CloseClipboard();
                } else GlobalFree(memory);
            }
            return 0;
        } else if (id == CTL_CREATE_FONT) {
            create_font_family(hwnd);
            return 0;
        } else if (id == CTL_LIBRARY) {
            MessageBoxW(hwnd, L"Thư viện font chưa sẵn sàng.", L"GoTV", MB_OK);
            return 0;
        }
        return 0;
    }
    case WM_CLOSE: DestroyWindow(hwnd); return 0;
    case WM_DESTROY:
        s_tool_window = NULL;
        for (guint i = 0; i < s->private_fonts->len; i++) {
            const gchar *font_path = g_ptr_array_index(s->private_fonts, i);
            gunichar2 *path = wide(font_path);
            if (!RemoveFontResourceExW((LPCWSTR)path, FR_PRIVATE, NULL)) {
                gchar *message = g_strdup_printf("Không thể nhả font GoTV đã nạp:\n%s", font_path);
                show_tool_error(hwnd, message);
                g_free(message);
            }
            g_free(path);
        }
        if (s->background_brush) DeleteObject(s->background_brush);
        if (s->surface_brush) DeleteObject(s->surface_brush);
        if (s->ui_font) DeleteObject(s->ui_font);
        if (s->input_font) DeleteObject(s->input_font);
        if (s->output_font) DeleteObject(s->output_font);
        if (s->font_config) g_key_file_unref(s->font_config);
        if (s->font_config_path) g_free(s->font_config_path);
        if (s->output_font_directory) g_free(s->output_font_directory);
        if (s->private_fonts) g_ptr_array_unref(s->private_fonts);
        if (s->generated_families) g_hash_table_unref(s->generated_families);
        if (s->missing_glyph_cache) g_hash_table_unref(s->missing_glyph_cache);
        g_free(s);
        s_tool = NULL;
        return 0;
    default: return DefWindowProcW(hwnd, msg, wp, lp);
    }
}

void WINAPI gtv_charset_tool_show(HWND owner) {
    if (s_tool_window && IsWindow(s_tool_window)) {
        ShowWindow(s_tool_window, SW_RESTORE);
        SetForegroundWindow(s_tool_window);
        return;
    }
    static const wchar_t class_name[] = L"GoTVCharsetToolC";
    WNDCLASSW cls = {0};
    cls.lpfnWndProc = charset_tool_proc;
    cls.hInstance = GetModuleHandleW(NULL);
    cls.hCursor = LoadCursorW(NULL, MAKEINTRESOURCEW(32512));
    cls.lpszClassName = class_name;
    if (!RegisterClassW(&cls) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
        MessageBoxW(owner, L"Không đăng ký được cửa sổ chuyển mã.", L"GoTV", MB_OK | MB_ICONERROR);
        return;
    }
    s_tool = g_new0(CharsetTool, 1);
    s_tool->private_fonts = g_ptr_array_new_with_free_func(g_free);
    s_tool->generated_families = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
    s_tool->missing_glyph_cache = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
    GError *error = NULL;
    if (!load_font_settings(s_tool, &error)) {
        gchar *message = g_strdup_printf("Không đọc được cấu hình font: %s",
                                         error ? error->message : "lỗi không xác định");
        gunichar2 *text = wide(message);
        MessageBoxW(owner, (wchar_t *)text, L"GoTV", MB_OK | MB_ICONERROR);
        g_free(text);
        g_free(message);
        g_clear_error(&error);
        g_ptr_array_unref(s_tool->private_fonts);
        g_hash_table_unref(s_tool->generated_families);
        g_hash_table_unref(s_tool->missing_glyph_cache);
        if (s_tool->font_config) g_key_file_unref(s_tool->font_config);
        g_free(s_tool->font_config_path);
        g_free(s_tool->output_font_directory);
        g_free(s_tool);
        s_tool = NULL;
        return;
    }
    HWND hwnd = CreateWindowExW(0, class_name, L"GoTV - Chuyển mã & Font",
        WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN, CW_USEDEFAULT, CW_USEDEFAULT,
        790, 700, owner, NULL, cls.hInstance, NULL);
    if (!hwnd) {
        if (s_tool->font_config) g_key_file_unref(s_tool->font_config);
        g_free(s_tool->font_config_path);
        g_free(s_tool->output_font_directory);
        g_ptr_array_unref(s_tool->private_fonts);
        g_hash_table_unref(s_tool->generated_families);
        g_hash_table_unref(s_tool->missing_glyph_cache);
        g_free(s_tool);
        s_tool = NULL;
        MessageBoxW(owner, L"Không mở được cửa sổ chuyển mã.", L"GoTV", MB_OK | MB_ICONERROR);
        return;
    }
    s_tool_window = hwnd;
    ShowWindow(hwnd, SW_SHOW);
    UpdateWindow(hwnd);
}
