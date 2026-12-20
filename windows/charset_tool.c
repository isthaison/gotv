#include "charset_tool.h"

#include "app.h"
#include "engine.h"
#include "font_builder.h"
#include "resource.h"
#include "win_ui.h"

#include <commdlg.h>
#include <glib/gstdio.h>
#include <shellapi.h>
#include <shlobj.h>
#include <wchar.h>

#define TIMER_CT_TOAST 4101

enum {
    CT_TAB_CONVERT = 0,
    CT_TAB_LIBRARY = 1
};

enum {
    HIT_CT_NONE = 0,
    HIT_CT_TAB_CONVERT = 10,
    HIT_CT_TAB_LIBRARY = 11,
    HIT_CT_LIB_OPEN_DIR = 20,
    HIT_CT_LIB_INSTALL = 21,
    HIT_CT_LIB_DELETE = 22,
    HIT_CT_LIB_REFRESH = 23,
    HIT_CT_LIB_CLOSE = 24,
    HIT_CT_LIB_SCROLLBAR = 25,
    HIT_CT_LIB_ROW_BASE = 1000
};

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
    GPtrArray *private_fonts;
    GHashTable *generated_families;
    GHashTable *missing_glyph_cache;
    int active_tab;
    int hover_id;
    GtvUiHit hits[128];
    GtvUiHitList hit_list;
    GtvUiScrollList lib_list;
    GPtrArray *library_fonts; /* GtvGeneratedFont* */
    GtvUiToast toast;
} CharsetTool;

static HWND s_tool_window;
static CharsetTool *s_tool;
static const gchar *s_charset_names[] = { "Unicode", "TCVN3 (ABC)", "VNI Windows", "VIQR" };
static const gchar *s_font_keys[] = { "unicode", "tcvn3", "vni", "viqr" };

static const char *ct_tr(const char *vi, const char *en) {
    return gtv_i18n_s(g_app.config.ui_lang, vi, en);
}

static gunichar2 *wide(const gchar *text) {
    return g_utf8_to_utf16(text ? text : "", -1, NULL, NULL, NULL);
}

static void set_ctl_text_u8(HWND ctl, const char *utf8) {
    if (!ctl) return;
    gunichar2 *w = wide(utf8);
    if (w) {
        SetWindowTextW(ctl, (LPCWSTR)w);
        g_free(w);
    }
}

static void set_window_visible_group(CharsetTool *s, gboolean show_convert) {
    int cmd = show_convert ? SW_SHOW : SW_HIDE;
    HWND ctls[] = {
        s->source_label, s->source_font_label, s->target_label, s->target_font_label,
        s->input_label, s->output_label, s->source_font, s->target_font,
        s->source_status, s->target_status, s->input, s->output,
        GetDlgItem(s->window, CTL_CREATE_FONT), GetDlgItem(s->window, CTL_CONVERT),
        GetDlgItem(s->window, CTL_SWAP), GetDlgItem(s->window, CTL_COPY),
        GetDlgItem(s->window, CTL_CLOSE)
    };
    for (guint i = 0; i < G_N_ELEMENTS(ctls); i++)
        if (ctls[i]) ShowWindow(ctls[i], cmd);
    for (guint i = 0; i < 4; i++) {
        if (s->source_pills[i]) ShowWindow(s->source_pills[i], cmd);
        if (s->target_pills[i]) ShowWindow(s->target_pills[i], cmd);
    }
}

static gint count_missing_glyphs_for_font(CharsetTool *s, const gchar *font_name, gint charset) {
    if (!s || !font_name || !*font_name || charset < 0 || charset > GTV_CHARSET_VIQR)
        return 0;
    if (charset == GTV_CHARSET_VIQR)
        return 0; /* VIQR uses pure ASCII */
    gchar *cache_key = g_strdup_printf("%s|%d", font_name, charset);
    gpointer cached = NULL;
    if (s->missing_glyph_cache && g_hash_table_lookup_extended(s->missing_glyph_cache, cache_key, NULL, &cached)) {
        g_free(cache_key);
        return GPOINTER_TO_INT(cached);
    }
    const wchar_t *sample = NULL;
    if (charset == GTV_CHARSET_UNICODE) {
        sample = L"\x0102\x00C2\x0110\x00CA\x00D4\x01A0\x01AF"
                 L"\x0103\x00E2\x0111\x00EA\x00F4\x01A1\x01B0"
                 L"\x00E1\x00E0\x1EA3\x00E3\x1EA1\x1EBF\x1EC1\x1EC3\x1EC5\x1EC7"
                 L"\x1EE9\x1EEB\x1EED\x1EEF\x1EF1";
    } else if (charset == GTV_CHARSET_TCVN3) {
        sample = L"\x00A1\x00A2\x00A3\x00A4\x00A5\x00A6\x00A7"
                 L"\x00A8\x00A9\x00AA\x00AB\x00AC\x00AD\x00AE"
                 L"\x00B5\x00B6\x00B7\x00B8\x00B9";
    } else if (charset == GTV_CHARSET_VNI) {
        sample = L"\x00D1\x00F1\x00D6\x00F6\x00D4\x00F4\x00CA\x00EA"
                 L"\x00C2\x00E2\x00E1\x00E0\x00E5\x00E3\x00E4";
    }
    gint missing = 0;
    if (sample) {
        HDC dc = GetDC(s->window);
        if (dc) {
            gunichar2 *face = wide(font_name);
            HFONT hf = gtv_ui_make_font_face(14, FW_NORMAL, gtv_ui_dpi(s->window),
                                             (const wchar_t *)face);
            g_free(face);
            if (hf) {
                HGDIOBJ old = SelectObject(dc, hf);
                int len = (int)wcslen(sample);
                WORD indices[64];
                if (len > 0 && len < 64 &&
                    GetGlyphIndicesW(dc, sample, len, indices, GGI_MARK_NONEXISTING_GLYPHS) != GDI_ERROR) {
                    for (int i = 0; i < len; i++) {
                        if (indices[i] == 0xFFFF) missing++;
                    }
                }
                SelectObject(dc, old);
                DeleteObject(hf);
            }
            ReleaseDC(s->window, dc);
        }
    }
    if (s->missing_glyph_cache)
        g_hash_table_replace(s->missing_glyph_cache, cache_key, GINT_TO_POINTER(missing));
    else
        g_free(cache_key);
    return missing;
}

static gchar *selected_font(HWND combo);

static void update_glyph_status_one(CharsetTool *s, HWND font_combo, HWND charset_combo, HWND status_ctl) {
    if (!s || !font_combo || !charset_combo || !status_ctl) return;
    gint charset = (gint)SendMessageW(charset_combo, CB_GETCURSEL, 0, 0);
    gchar *font_name = selected_font(font_combo);
    gint missing = count_missing_glyphs_for_font(s, font_name, charset);
    gchar *lower = g_ascii_strdown(font_name, -1);
    gboolean is_gotv = s->generated_families && g_hash_table_contains(s->generated_families, lower);
    g_free(lower);
    gchar *msg = NULL;
    if (missing > 0) {
        msg = g_strdup_printf(
            ct_tr("\xE2\x9A\xA0 Font thiếu %d ký tự cho %s — có thể dùng 'Tạo font'.",
                  "\xE2\x9A\xA0 Font is missing %d glyphs for %s — try 'Create font'."),
            missing, s_charset_names[charset]);
    } else if (is_gotv) {
        msg = g_strdup_printf(
            ct_tr("\xE2\x9C\x93 Font GoTV tương thích %s.",
                  "\xE2\x9C\x93 GoTV generated font for %s."),
            s_charset_names[charset]);
    } else {
        msg = g_strdup_printf(
            ct_tr("\xE2\x9C\x93 Font hỗ trợ đầy đủ ký tự %s.",
                  "\xE2\x9C\x93 Font supports %s glyphs."),
            s_charset_names[charset]);
    }
    set_ctl_text_u8(status_ctl, msg);
    g_free(msg);
    g_free(font_name);
}

static void update_glyph_statuses(CharsetTool *s) {
    update_glyph_status_one(s, s->source_font, s->source_charset, s->source_status);
    update_glyph_status_one(s, s->target_font, s->target_charset, s->target_status);
}

static void reload_library_fonts(CharsetTool *s) {
    if (!s) return;
    if (!s->library_fonts)
        s->library_fonts = g_ptr_array_new_with_free_func((GDestroyNotify)gtv_generated_font_free);
    else
        g_ptr_array_set_size(s->library_fonts, 0);

    if (!s->output_font_directory || !g_file_test(s->output_font_directory, G_FILE_TEST_IS_DIR)) {
        s->lib_list.total = 0;
        s->lib_list.selected = -1;
        gtv_ui_list_clamp(&s->lib_list);
        return;
    }
    GDir *dir = g_dir_open(s->output_font_directory, 0, NULL);
    if (!dir) return;
    const gchar *name;
    while ((name = g_dir_read_name(dir))) {
        gchar *lower = g_ascii_strdown(name, -1);
        gboolean ok = g_str_has_suffix(lower, ".ttf") || g_str_has_suffix(lower, ".otf");
        g_free(lower);
        if (!ok) continue;
        gchar *path = g_build_filename(s->output_font_directory, name, NULL);
        if (!g_file_test(path, G_FILE_TEST_IS_REGULAR)) {
            g_free(path);
            continue;
        }
        GtvGeneratedFont *f = gtv_font_builder_inspect(path, NULL);
        if (f) g_ptr_array_add(s->library_fonts, f);
        g_free(path);
    }
    g_dir_close(dir);
    s->lib_list.total = (int)s->library_fonts->len;
    if (s->lib_list.selected >= s->lib_list.total)
        s->lib_list.selected = s->lib_list.total - 1;
    gtv_ui_list_clamp(&s->lib_list);
}

static inline gint scale_px(gint value, HWND hwnd) {
    return gtv_ui_scale_hwnd(value, hwnd);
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

    gchar *status = g_strdup_printf(
        ct_tr("Đã tạo %u biến thể trong family %s.", "Generated %u variants in family %s."),
        generated->len, first->family);
    set_ctl_text_u8(s_tool->target_status, status);
    gtv_ui_toast_show(&s_tool->toast, hwnd, TIMER_CT_TOAST, status, GTV_UI_TOAST_SUCCESS, 3000);
    g_free(status);
    reload_library_fonts(s_tool);
    g_ptr_array_unref(generated);
    g_free(output_dir);
}

static void create_controls(HWND hwnd) {
    struct { UINT id; const char *vi; const char *en; } labels[] = {
        { CTL_SOURCE_LABEL,      "Bảng mã nguồn", "Source charset" },
        { CTL_SOURCE_FONT_LABEL, "Font nguồn",    "Source font" },
        { CTL_INPUT_LABEL,       "Văn bản nguồn", "Source text" },
        { CTL_OUTPUT_LABEL,      "Kết quả",       "Converted result" },
        { CTL_TARGET_LABEL,      "Bảng mã đích",  "Target charset" },
        { CTL_TARGET_FONT_LABEL, "Font đích",     "Target font" }
    };
    for (guint i = 0; i < G_N_ELEMENTS(labels); i++) {
        gunichar2 *wt = wide(ct_tr(labels[i].vi, labels[i].en));
        HWND label = create_control(hwnd, L"STATIC", (const wchar_t *)wt, SS_LEFT, labels[i].id);
        g_free(wt);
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
    gtv_ui_apply_control_theme(s_tool->source_font);
    gtv_ui_apply_control_theme(s_tool->target_font);
    gtv_ui_apply_control_theme(s_tool->input);
    gtv_ui_apply_control_theme(s_tool->output);

    for (guint i = 0; i < G_N_ELEMENTS(s_charset_names); i++) {
        gunichar2 *label = wide(s_charset_names[i]);
        s_tool->source_pills[i] = create_control(hwnd, L"BUTTON", (wchar_t *)label,
            BS_OWNERDRAW, CTL_SOURCE_PILL + i);
        s_tool->target_pills[i] = create_control(hwnd, L"BUTTON", (wchar_t *)label,
            BS_OWNERDRAW, CTL_TARGET_PILL + i);
        gtv_ui_enable_button_hover(s_tool->source_pills[i]);
        gtv_ui_enable_button_hover(s_tool->target_pills[i]);
        SendMessageW(s_tool->source_charset, CB_ADDSTRING, 0, (LPARAM)label);
        SendMessageW(s_tool->target_charset, CB_ADDSTRING, 0, (LPARAM)label);
        g_free(label);
    }
    SendMessageW(s_tool->source_charset, CB_SETCURSEL, GTV_CHARSET_UNICODE, 0);
    SendMessageW(s_tool->target_charset, CB_SETCURSEL, GTV_CHARSET_TCVN3, 0);
    ShowWindow(s_tool->source_charset, SW_HIDE);
    ShowWindow(s_tool->target_charset, SW_HIDE);

    struct { UINT id; const char *vi; const char *en; } buttons[] = {
        { CTL_CREATE_FONT, "Tạo font",   "Create font" },
        { CTL_CONVERT,     "Chuyển đổi", "Convert" },
        { CTL_SWAP,        "Đổi chiều",  "Swap" },
        { CTL_COPY,        "Sao chép",   "Copy" },
        { CTL_CLOSE,       "Đóng",       "Close" }
    };
    for (guint i = 0; i < G_N_ELEMENTS(buttons); i++) {
        gunichar2 *wt = wide(ct_tr(buttons[i].vi, buttons[i].en));
        HWND btn = create_control(hwnd, L"BUTTON", (const wchar_t *)wt, BS_OWNERDRAW, buttons[i].id);
        g_free(wt);
        gtv_ui_enable_button_hover(btn);
    }

    set_font_choices(s_tool->source_font);
    set_font_choices(s_tool->target_font);
    select_charset_font(s_tool->source_font, GTV_CHARSET_UNICODE);
    select_charset_font(s_tool->target_font, GTV_CHARSET_TCVN3);
    update_preview_fonts(s_tool);
    update_glyph_statuses(s_tool);
}

static void update_layout(HWND hwnd) {
    RECT r;
    GetClientRect(hwnd, &r);
    gint w = r.right, h = r.bottom, pad = scale_px(18, hwnd), gap = scale_px(8, hwnd);
    gint top_offset = scale_px(46, hwnd); /* space for underline tabs header */
    gint label_h = scale_px(20, hwnd);
    gint control_h = scale_px(32, hwnd), status_h = scale_px(18, hwnd);
    gint button_h = scale_px(34, hwnd), button_y = h - pad - button_h;
    gint toast_reserve = scale_px(36, hwnd);
    gint output_h = scale_px(148, hwnd), output_y = button_y - toast_reserve - output_h;
    gint source_y = top_offset + scale_px(6, hwnd);
    gint target_y = source_y + scale_px(92, hwnd);
    gint input_y = target_y + scale_px(94, hwnd);
    gint half = (w - pad * 2 - gap) / 2;
    gint left = pad, right = left + half + gap;

    MoveWindow(s_tool->source_label, left + scale_px(10, hwnd), source_y + scale_px(6, hwnd), half - scale_px(12, hwnd), label_h, TRUE);
    MoveWindow(s_tool->source_font_label, right, source_y + scale_px(6, hwnd), half - scale_px(10, hwnd), label_h, TRUE);
    MoveWindow(s_tool->target_label, left + scale_px(10, hwnd), target_y + scale_px(6, hwnd), half - scale_px(12, hwnd), label_h, TRUE);
    MoveWindow(s_tool->target_font_label, right, target_y + scale_px(6, hwnd), half - scale_px(10, hwnd), label_h, TRUE);
    for (gint i = 0; i < 4; i++) {
        gint pill_area = half - scale_px(10, hwnd);
        gint pw = pill_area / 4 - scale_px(4, hwnd);
        gint x = left + scale_px(10, hwnd) + i * (pill_area / 4);
        MoveWindow(s_tool->source_pills[i], x, source_y + scale_px(28, hwnd), pw, control_h, TRUE);
        MoveWindow(s_tool->target_pills[i], x, target_y + scale_px(28, hwnd), pw, control_h, TRUE);
    }
    MoveWindow(s_tool->source_charset, left + scale_px(10, hwnd), source_y + scale_px(28, hwnd), half - scale_px(12, hwnd), control_h, TRUE);
    MoveWindow(s_tool->source_font, right, source_y + scale_px(28, hwnd), half - scale_px(10, hwnd), control_h, TRUE);
    MoveWindow(s_tool->target_charset, left + scale_px(10, hwnd), target_y + scale_px(28, hwnd), half - scale_px(12, hwnd), control_h, TRUE);
    MoveWindow(s_tool->target_font, right, target_y + scale_px(28, hwnd), half - scale_px(10, hwnd), control_h, TRUE);
    MoveWindow(s_tool->source_status, left + scale_px(10, hwnd), source_y + scale_px(64, hwnd), w - pad * 2 - scale_px(20, hwnd), status_h, TRUE);
    MoveWindow(s_tool->target_status, left + scale_px(10, hwnd), target_y + scale_px(64, hwnd), w - pad * 2 - scale_px(20, hwnd), status_h, TRUE);
    MoveWindow(s_tool->input_label, left, input_y, w - pad * 2, label_h, TRUE);
    gint input_h = output_y - gap - input_y - label_h;
    if (input_h < scale_px(60, hwnd)) input_h = scale_px(60, hwnd);
    MoveWindow(s_tool->input, left, input_y + label_h, w - pad * 2, input_h, TRUE);
    MoveWindow(s_tool->output_label, left, output_y, w - pad * 2, label_h, TRUE);
    MoveWindow(s_tool->output, left, output_y + label_h, w - pad * 2, output_h - label_h, TRUE);

    HWND buttons[] = { GetDlgItem(hwnd, CTL_CREATE_FONT), GetDlgItem(hwnd, CTL_CONVERT),
        GetDlgItem(hwnd, CTL_SWAP), GetDlgItem(hwnd, CTL_COPY),
        GetDlgItem(hwnd, CTL_CLOSE) };
    gint bw = (w - pad * 2 - gap * 4) / 5;
    for (gint i = 0; i < 5; i++)
        MoveWindow(buttons[i], pad + i * (bw + gap), button_y, bw, button_h, TRUE);
}

static void paint_charset_window(HWND hwnd, HDC out_hdc, int cw, int ch) {
    CharsetTool *s = s_tool;
    UINT dpi = gtv_ui_dpi(hwnd);
    GtvUiCanvas cv;
    if (!gtv_ui_canvas_begin(&cv, out_hdc, cw, ch)) return;
    HDC mem = cv.mem_dc;
    GpGraphics *g = cv.g;
    const GtvUiPalette *pal = gtv_ui_palette();

    gtv_ui_hit_reset(&s->hit_list);
    gtv_ui_fill_round_rect(g, 0, 0, (REAL)cw, (REAL)ch, 0, pal->bg, 0);

    HFONT f_tab = gtv_ui_make_font(13, FW_SEMIBOLD, dpi);
    HFONT f_hdr = gtv_ui_make_font(12, FW_SEMIBOLD, dpi);
    HFONT f_txt = gtv_ui_make_font(12, FW_NORMAL, dpi);
    HFONT f_sub = gtv_ui_make_font(11, FW_NORMAL, dpi);
    HFONT f_btn = gtv_ui_make_font(12, FW_MEDIUM, dpi);

    int pad = gtv_ui_scale(18, dpi);
    int gap = gtv_ui_scale(8, dpi);

    /* Top underline tabs: Convert | Font Library */
    const GtvUiTabItem tabs[2] = {
        { .label = ct_tr("Chuyển mã", "Convert"),       .id = HIT_CT_TAB_CONVERT },
        { .label = ct_tr("Thư viện font", "Font Library"), .id = HIT_CT_TAB_LIBRARY },
    };
    RECT tab_rc = { pad, gtv_ui_scale(8, dpi), pad + gtv_ui_scale(280, dpi), gtv_ui_scale(42, dpi) };
    gtv_ui_draw_tabs(g, mem, pal, &s->hit_list, tab_rc, tabs, 2,
                     s->active_tab, s->hover_id, GTV_UI_TABS_UNDERLINE, f_tab, dpi);

    if (s->active_tab == CT_TAB_CONVERT) {
        int top_offset = gtv_ui_scale(46, dpi);
        int source_y = top_offset + gtv_ui_scale(6, dpi);
        int target_y = source_y + gtv_ui_scale(92, dpi);
        gtv_ui_draw_card(g, pal, pad, source_y, cw - pad * 2, gtv_ui_scale(86, dpi), dpi);
        gtv_ui_draw_card(g, pal, pad, target_y, cw - pad * 2, gtv_ui_scale(86, dpi), dpi);
    } else {
        /* Tab 2: Font Library */
        int y = gtv_ui_scale(54, dpi);
        gchar *dir_lbl = g_strdup_printf("%s: %s",
            ct_tr("Thư mục font GoTV", "GoTV font folder"),
            s->output_font_directory ? s->output_font_directory : "");
        RECT drc = { pad, y, cw - pad, y + gtv_ui_scale(22, dpi) };
        gtv_ui_draw_text_u8(mem, dir_lbl, &drc, pal->text_secondary, f_sub,
                            DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
        g_free(dir_lbl);
        y += gtv_ui_scale(28, dpi);

        int btn_h = gtv_ui_scale(34, dpi);
        int btn_y = ch - pad - btn_h;
        int toast_h = gtv_ui_scale(28, dpi);
        int list_h = btn_y - toast_h - gtv_ui_scale(14, dpi) - y;
        if (list_h < gtv_ui_scale(140, dpi)) list_h = gtv_ui_scale(140, dpi);

        gtv_ui_draw_card(g, pal, pad, y, cw - pad * 2, list_h, dpi);

        int hdr_h = gtv_ui_scale(30, dpi);
        int col1 = (cw - pad * 2) * 42 / 100;
        int col2 = (cw - pad * 2) * 24 / 100;
        RECT h1 = { pad + gtv_ui_scale(14, dpi), y + gtv_ui_scale(4, dpi), pad + col1, y + hdr_h };
        RECT h2 = { pad + col1 + gtv_ui_scale(8, dpi), y + gtv_ui_scale(4, dpi), pad + col1 + col2, y + hdr_h };
        RECT h3 = { pad + col1 + col2 + gtv_ui_scale(8, dpi), y + gtv_ui_scale(4, dpi), cw - pad - gtv_ui_scale(16, dpi), y + hdr_h };
        gtv_ui_draw_text_u8(mem, ct_tr("Tên Family", "Family"), &h1, pal->text_secondary, f_hdr, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        gtv_ui_draw_text_u8(mem, ct_tr("Kiểu", "Style"), &h2, pal->text_secondary, f_hdr, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        gtv_ui_draw_text_u8(mem, ct_tr("Bảng mã", "Charset"), &h3, pal->text_secondary, f_hdr, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        gtv_ui_fill_round_rect(g, (REAL)(pad + gtv_ui_scale(10, dpi)), (REAL)(y + hdr_h),
                               (REAL)(cw - pad * 2 - gtv_ui_scale(20, dpi)), 1.0f, 0.0f, pal->divider, 0);

        int row_h = gtv_ui_scale(30, dpi);
        int ry = y + hdr_h + gtv_ui_scale(6, dpi);
        int body_h = (y + list_h - gtv_ui_scale(8, dpi)) - ry;
        s->lib_list.visible_rows = body_h > 0 ? (body_h / row_h) : 1;
        s->lib_list.total = s->library_fonts ? (int)s->library_fonts->len : 0;
        gtv_ui_list_clamp(&s->lib_list);

        RECT sb_area = { pad, ry, cw - pad - gtv_ui_scale(4, dpi), ry + s->lib_list.visible_rows * row_h };
        int sb_res = gtv_ui_list_draw_scrollbar(g, pal, &s->lib_list, &s->hit_list,
                                                HIT_CT_LIB_SCROLLBAR, s->hover_id, sb_area, dpi);

        if (!s->library_fonts || s->library_fonts->len == 0) {
            RECT erc = { pad + gtv_ui_scale(14, dpi), ry + gtv_ui_scale(8, dpi), cw - pad - gtv_ui_scale(14, dpi), ry + row_h + gtv_ui_scale(8, dpi) };
            gtv_ui_draw_text_u8(mem, ct_tr("Chưa có font GoTV nào. Hãy dùng nút 'Tạo font' ở tab Chuyển mã.",
                                           "No generated fonts yet. Use 'Create font' in the Convert tab."),
                                &erc, pal->text_muted, f_txt, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        } else {
            for (int r = 0; r < s->lib_list.visible_rows && (s->lib_list.scroll_pos + r) < s->lib_list.total; r++) {
                int idx = s->lib_list.scroll_pos + r;
                const GtvGeneratedFont *f = g_ptr_array_index(s->library_fonts, (guint)idx);
                int row_y = ry + r * row_h;
                int hid = HIT_CT_LIB_ROW_BASE + idx;
                RECT rr = { pad + gtv_ui_scale(8, dpi), row_y, cw - pad - gtv_ui_scale(8, dpi) - sb_res, row_y + row_h };
                gtv_ui_list_draw_row_bg(g, pal, rr, idx == s->lib_list.selected, s->hover_id == hid, dpi);
                RECT c1 = { rr.left + gtv_ui_scale(8, dpi), row_y, pad + col1, row_y + row_h };
                RECT c2 = { pad + col1 + gtv_ui_scale(8, dpi), row_y, pad + col1 + col2, row_y + row_h };
                RECT c3 = { pad + col1 + col2 + gtv_ui_scale(8, dpi), row_y, rr.right - gtv_ui_scale(8, dpi), row_y + row_h };
                gtv_ui_draw_text_u8(mem, f->family ? f->family : "", &c1, pal->text_primary, f_txt, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
                gtv_ui_draw_text_u8(mem, f->style ? f->style : "Regular", &c2, pal->text_secondary, f_sub, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
                const char *cs_name = (f->charset >= 0 && f->charset < 4) ? s_charset_names[f->charset] : "?";
                gtv_ui_draw_text_u8(mem, cs_name, &c3, pal->text_secondary, f_sub, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
                gtv_ui_hit_push(&s->hit_list, rr, hid, TRUE);
            }
        }

        /* Library action buttons */
        gboolean has_sel = (s->library_fonts && s->lib_list.selected >= 0 &&
                            s->lib_list.selected < (int)s->library_fonts->len);
        struct { int id; const char *vi; const char *en; gboolean primary; gboolean enabled; } lib_btns[5] = {
            { HIT_CT_LIB_INSTALL,  "Cài đặt font", "Install font", TRUE,  has_sel },
            { HIT_CT_LIB_DELETE,   "Xoá font",     "Delete",       FALSE, has_sel },
            { HIT_CT_LIB_OPEN_DIR, "Mở thư mục",   "Open folder",  FALSE, TRUE },
            { HIT_CT_LIB_REFRESH,  "Làm mới",      "Refresh",      FALSE, TRUE },
            { HIT_CT_LIB_CLOSE,    "Đóng",         "Close",        FALSE, TRUE },
        };
        int bw = (cw - pad * 2 - gap * 4) / 5;
        for (int i = 0; i < 5; i++) {
            RECT brc = { pad + i * (bw + gap), btn_y, pad + i * (bw + gap) + bw, btn_y + btn_h };
            gtv_ui_draw_button(g, mem, pal, brc, ct_tr(lib_btns[i].vi, lib_btns[i].en),
                               lib_btns[i].primary, s->hover_id == lib_btns[i].id,
                               lib_btns[i].enabled, f_btn, dpi);
            gtv_ui_hit_push(&s->hit_list, brc, lib_btns[i].id, lib_btns[i].enabled);
        }
    }

    /* Toast banner just above the bottom button bar */
    if (s->toast.visible) {
        int btn_h = gtv_ui_scale(34, dpi);
        int toast_h = gtv_ui_scale(28, dpi);
        int ty = ch - pad - btn_h - toast_h - gtv_ui_scale(6, dpi);
        RECT toast_rc = { pad, ty, cw - pad, ty + toast_h };
        gtv_ui_draw_toast(g, mem, pal, &s->toast, toast_rc, f_sub, dpi);
    }

    DeleteObject(f_tab);
    DeleteObject(f_hdr);
    DeleteObject(f_txt);
    DeleteObject(f_sub);
    DeleteObject(f_btn);
    gtv_ui_canvas_end(&cv);
}

static void lib_install_selected(HWND hwnd, CharsetTool *s) {
    if (!s->library_fonts || s->lib_list.selected < 0 ||
        s->lib_list.selected >= (int)s->library_fonts->len) return;
    const GtvGeneratedFont *f = g_ptr_array_index(s->library_fonts, (guint)s->lib_list.selected);
    if (!f || !f->path) return;
    gunichar2 *wpath = wide(f->path);
    if (wpath) {
        ShellExecuteW(hwnd, L"open", (LPCWSTR)wpath, NULL, NULL, SW_SHOWNORMAL);
        g_free(wpath);
        gtv_ui_toast_show(&s->toast, hwnd, TIMER_CT_TOAST,
                          ct_tr("Đã mở trình cài đặt font của Windows.", "Opened Windows Font Installer."),
                          GTV_UI_TOAST_INFO, 2500);
    }
}

static void lib_delete_selected(HWND hwnd, CharsetTool *s) {
    if (!s->library_fonts || s->lib_list.selected < 0 ||
        s->lib_list.selected >= (int)s->library_fonts->len) return;
    const GtvGeneratedFont *f = g_ptr_array_index(s->library_fonts, (guint)s->lib_list.selected);
    if (!f || !f->path) return;

    /* Unload private font if loaded */
    gunichar2 *wpath = wide(f->path);
    if (wpath) {
        RemoveFontResourceExW((LPCWSTR)wpath, FR_PRIVATE, NULL);
        g_free(wpath);
    }
    for (guint i = 0; i < s->private_fonts->len; i++) {
        if (g_strcmp0(g_ptr_array_index(s->private_fonts, i), f->path) == 0) {
            g_ptr_array_remove_index(s->private_fonts, i);
            break;
        }
    }
    if (g_remove(f->path) == 0) {
        reload_library_fonts(s);
        set_font_choices(s->source_font);
        set_font_choices(s->target_font);
        select_charset_font(s->source_font, (gint)SendMessageW(s->source_charset, CB_GETCURSEL, 0, 0));
        select_charset_font(s->target_font, (gint)SendMessageW(s->target_charset, CB_GETCURSEL, 0, 0));
        update_preview_fonts(s);
        update_glyph_statuses(s);
        gtv_ui_toast_show(&s->toast, hwnd, TIMER_CT_TOAST,
                          ct_tr("Đã xoá font khỏi thư viện.", "Deleted font from library."),
                          GTV_UI_TOAST_SUCCESS, 2500);
    } else {
        gtv_ui_toast_show(&s->toast, hwnd, TIMER_CT_TOAST,
                          ct_tr("Không thể xoá file font (đang được sử dụng).", "Could not delete font file (in use)."),
                          GTV_UI_TOAST_ERROR, 3000);
    }
    InvalidateRect(hwnd, NULL, FALSE);
}

static BOOL draw_item_themed(const DRAWITEMSTRUCT *item) {
    const GtvUiPalette *pal = gtv_ui_palette();
    if (item->CtlType == ODT_COMBOBOX)
        return gtv_ui_draw_owner_combo(item, pal);
    if (item->CtlType != ODT_BUTTON) return FALSE;
    UINT id = item->CtlID;
    BOOL active = (id == CTL_CONVERT);
    BOOL in_card = FALSE;
    if (id >= CTL_SOURCE_PILL && id < CTL_SOURCE_PILL + 4) {
        active = (id - CTL_SOURCE_PILL) == (UINT)SendMessageW(s_tool->source_charset, CB_GETCURSEL, 0, 0);
        in_card = TRUE;
    } else if (id >= CTL_TARGET_PILL && id < CTL_TARGET_PILL + 4) {
        active = (id - CTL_TARGET_PILL) == (UINT)SendMessageW(s_tool->target_charset, CB_GETCURSEL, 0, 0);
        in_card = TRUE;
    }
    return gtv_ui_draw_owner_button(item, pal, active,
                                    in_card ? pal->surface_rgb : pal->bg_rgb);
}

static void charset_tool_apply_theme(HWND hwnd, CharsetTool *s) {
    const GtvUiPalette *pal = gtv_ui_palette();
    if (s->background_brush) DeleteObject(s->background_brush);
    if (s->surface_brush) DeleteObject(s->surface_brush);
    s->background_brush = CreateSolidBrush(pal->bg_rgb);
    s->surface_brush = CreateSolidBrush(pal->surface_rgb);
    gtv_ui_apply_dwm_frame(hwnd, FALSE);
    gtv_ui_apply_control_theme(s->source_font);
    gtv_ui_apply_control_theme(s->target_font);
    gtv_ui_apply_control_theme(s->input);
    gtv_ui_apply_control_theme(s->output);
    RedrawWindow(hwnd, NULL, NULL, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN);
}

static LRESULT CALLBACK charset_tool_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    CharsetTool *s = s_tool;
    if (msg == WM_CREATE) {
        s->window = hwnd;
        gtv_ui_gdip_acquire();
        gtv_ui_hit_init(&s->hit_list, s->hits, (int)G_N_ELEMENTS(s->hits));
        gtv_ui_list_reset(&s->lib_list);
        gtv_ui_register_themed_window(hwnd);
        const GtvUiPalette *pal = gtv_ui_palette();
        s->background_brush = CreateSolidBrush(pal->bg_rgb);
        s->surface_brush = CreateSolidBrush(pal->surface_rgb);
        s->ui_font = gtv_ui_make_font(13, FW_NORMAL, gtv_ui_dpi(hwnd));
        gtv_ui_apply_dwm_frame(hwnd, FALSE);
        GError *error = NULL;
        if (!load_generated_fonts(s, &error)) {
            show_tool_error(hwnd, error ? error->message : "Không nạp được font đã tạo.");
            g_clear_error(&error);
        }
        reload_library_fonts(s);
        create_controls(hwnd);
        update_layout(hwnd);
        return 0;
    }
    if (!s || s->window != hwnd) return DefWindowProcW(hwnd, msg, wp, lp);
    switch (msg) {
    case WM_GTV_THEME_CHANGED:
        charset_tool_apply_theme(hwnd, s);
        return 0;
    case WM_TIMER:
        if (wp == TIMER_CT_TOAST) {
            gtv_ui_toast_tick(&s->toast, hwnd, TIMER_CT_TOAST);
            return 0;
        }
        break;
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC hdc = BeginPaint(hwnd, &ps);
        RECT r;
        GetClientRect(hwnd, &r);
        if (r.right > 0 && r.bottom > 0)
            paint_charset_window(hwnd, hdc, r.right, r.bottom);
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_SIZE:
        update_layout(hwnd);
        InvalidateRect(hwnd, NULL, FALSE);
        return 0;
    case WM_LBUTTONDOWN: {
        if (s->active_tab == CT_TAB_LIBRARY) {
            POINT pt = { (short)LOWORD(lp), (short)HIWORD(lp) };
            if (gtv_ui_list_sb_down(&s->lib_list, hwnd, pt)) {
                InvalidateRect(hwnd, NULL, FALSE);
                return 0;
            }
        }
        break;
    }
    case WM_MOUSEMOVE: {
        TRACKMOUSEEVENT tme = { sizeof(tme), TME_LEAVE, hwnd, 0 };
        TrackMouseEvent(&tme);
        POINT pt = { (short)LOWORD(lp), (short)HIWORD(lp) };
        if (gtv_ui_list_sb_move(&s->lib_list, pt)) {
            InvalidateRect(hwnd, NULL, FALSE);
            return 0;
        }
        int hid = gtv_ui_hit_find(&s->hit_list, pt, HIT_CT_NONE);
        if (hid != s->hover_id) {
            s->hover_id = hid;
            InvalidateRect(hwnd, NULL, FALSE);
        }
        SetCursor(LoadCursorW(NULL, (LPCWSTR)(hid != HIT_CT_NONE ? IDC_HAND : IDC_ARROW)));
        return 0;
    }
    case WM_MOUSELEAVE:
        if (s->hover_id != HIT_CT_NONE) {
            s->hover_id = HIT_CT_NONE;
            InvalidateRect(hwnd, NULL, FALSE);
        }
        return 0;
    case WM_MOUSEWHEEL:
        if (s->active_tab == CT_TAB_LIBRARY) {
            if (gtv_ui_list_wheel(&s->lib_list, GET_WHEEL_DELTA_WPARAM(wp), 40))
                InvalidateRect(hwnd, NULL, FALSE);
            return 0;
        }
        break;
    case WM_LBUTTONUP: {
        if (gtv_ui_list_sb_up(&s->lib_list)) return 0;
        POINT pt = { (short)LOWORD(lp), (short)HIWORD(lp) };
        int hid = gtv_ui_hit_find(&s->hit_list, pt, HIT_CT_NONE);
        if (hid == HIT_CT_TAB_CONVERT || hid == HIT_CT_TAB_LIBRARY) {
            int next_tab = (hid == HIT_CT_TAB_LIBRARY) ? CT_TAB_LIBRARY : CT_TAB_CONVERT;
            if (next_tab != s->active_tab) {
                s->active_tab = next_tab;
                if (next_tab == CT_TAB_LIBRARY) reload_library_fonts(s);
                set_window_visible_group(s, next_tab == CT_TAB_CONVERT);
                InvalidateRect(hwnd, NULL, FALSE);
            }
            return 0;
        } else if (hid >= HIT_CT_LIB_ROW_BASE) {
            s->lib_list.selected = hid - HIT_CT_LIB_ROW_BASE;
            InvalidateRect(hwnd, NULL, FALSE);
            return 0;
        } else if (hid == HIT_CT_LIB_OPEN_DIR) {
            if (s->output_font_directory) {
                g_mkdir_with_parents(s->output_font_directory, 0755);
                gunichar2 *wdir = wide(s->output_font_directory);
                if (wdir) {
                    ShellExecuteW(hwnd, L"open", (LPCWSTR)wdir, NULL, NULL, SW_SHOWNORMAL);
                    g_free(wdir);
                }
            }
            return 0;
        } else if (hid == HIT_CT_LIB_INSTALL) {
            lib_install_selected(hwnd, s);
            return 0;
        } else if (hid == HIT_CT_LIB_DELETE) {
            lib_delete_selected(hwnd, s);
            return 0;
        } else if (hid == HIT_CT_LIB_REFRESH) {
            reload_library_fonts(s);
            gtv_ui_toast_show(&s->toast, hwnd, TIMER_CT_TOAST,
                              ct_tr("Đã làm mới thư viện font.", "Refreshed font library."),
                              GTV_UI_TOAST_INFO, 1800);
            InvalidateRect(hwnd, NULL, FALSE);
            return 0;
        } else if (hid == HIT_CT_LIB_CLOSE) {
            DestroyWindow(hwnd);
            return 0;
        }
        return 0;
    }
    case WM_CTLCOLORSTATIC: {
        const GtvUiPalette *pal = gtv_ui_palette();
        HWND ctl = (HWND)lp;
        BOOL is_status = (ctl == s->source_status || ctl == s->target_status);
        BOOL in_card = is_status ||
                       ctl == s->source_label || ctl == s->source_font_label ||
                       ctl == s->target_label || ctl == s->target_font_label;
        SetBkMode((HDC)wp, TRANSPARENT);
        SetTextColor((HDC)wp, is_status ? pal->text_secondary : pal->text_primary);
        return (LRESULT)(in_card ? s->surface_brush : s->background_brush);
    }
    case WM_CTLCOLOREDIT:
    case WM_CTLCOLORLISTBOX: {
        const GtvUiPalette *pal = gtv_ui_palette();
        SetBkColor((HDC)wp, pal->surface_rgb);
        SetTextColor((HDC)wp, pal->text_primary);
        return (LRESULT)s->surface_brush;
    }
    case WM_DRAWITEM:
        if (draw_item_themed((DRAWITEMSTRUCT *)lp)) return TRUE;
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
                update_glyph_statuses(s);
                InvalidateRect(hwnd, NULL, FALSE);
            } else if ((HWND)lp == s->source_font || (HWND)lp == s->target_font) {
                HWND charset_combo = (HWND)lp == s->source_font ? s->source_charset : s->target_charset;
                gint charset = (gint)SendMessageW(charset_combo, CB_GETCURSEL, 0, 0);
                GError *error = NULL;
                if (!save_charset_font((HWND)lp, charset, &error)) {
                    gchar *message = g_strdup_printf("Không lưu được font đã chọn: %s",
                                                     error ? error->message : "lỗi không xác định");
                    show_tool_error(hwnd, message);
                    g_free(message);
                    g_clear_error(&error);
                }
                update_preview_fonts(s);
                update_glyph_statuses(s);
            }
            return 0;
        }
        if (id >= CTL_SOURCE_PILL && id < CTL_SOURCE_PILL + 4) {
            SendMessageW(s->source_charset, CB_SETCURSEL, id - CTL_SOURCE_PILL, 0);
            select_charset_font(s->source_font, (gint)(id - CTL_SOURCE_PILL));
            update_preview_fonts(s);
            update_glyph_statuses(s);
            InvalidateRect(hwnd, NULL, FALSE);
        } else if (id >= CTL_TARGET_PILL && id < CTL_TARGET_PILL + 4) {
            SendMessageW(s->target_charset, CB_SETCURSEL, id - CTL_TARGET_PILL, 0);
            select_charset_font(s->target_font, (gint)(id - CTL_TARGET_PILL));
            update_preview_fonts(s);
            update_glyph_statuses(s);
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
                gtv_ui_toast_show(&s->toast, hwnd, TIMER_CT_TOAST,
                                  ct_tr("Văn bản nguồn không hợp lệ.", "Invalid source text."),
                                  GTV_UI_TOAST_ERROR, 2600);
                return 0;
            }
            gchar *converted = gtv_charset_convert_between_utf8(utf8, from, to);
            g_free(utf8);
            if (!converted) {
                gtv_ui_toast_show(&s->toast, hwnd, TIMER_CT_TOAST,
                                  ct_tr("Không thể chuyển đổi văn bản.", "Could not convert text."),
                                  GTV_UI_TOAST_ERROR, 2600);
                return 0;
            }
            gunichar2 *result = g_utf8_to_utf16(converted, -1, NULL, NULL, NULL);
            g_free(converted);
            if (!result) {
                gtv_ui_toast_show(&s->toast, hwnd, TIMER_CT_TOAST,
                                  ct_tr("Kết quả chuyển đổi không hợp lệ.", "Invalid conversion result."),
                                  GTV_UI_TOAST_ERROR, 2600);
                return 0;
            }
            SetWindowTextW(s->output, (wchar_t *)result);
            g_free(result);
            gtv_ui_toast_show(&s->toast, hwnd, TIMER_CT_TOAST,
                              ct_tr("Đã chuyển đổi văn bản.", "Text converted."),
                              GTV_UI_TOAST_SUCCESS, 2000);
            return 0;
        } else if (id == CTL_SWAP) {
            LRESULT from = SendMessageW(s->source_charset, CB_GETCURSEL, 0, 0);
            LRESULT to = SendMessageW(s->target_charset, CB_GETCURSEL, 0, 0);
            SendMessageW(s->source_charset, CB_SETCURSEL, to, 0);
            SendMessageW(s->target_charset, CB_SETCURSEL, from, 0);
            select_charset_font(s->source_font, (gint)to);
            select_charset_font(s->target_font, (gint)from);
            gint in_len = GetWindowTextLengthW(s->input), out_len = GetWindowTextLengthW(s->output);
            wchar_t *in_text = g_new0(wchar_t, (gsize)in_len + 1);
            wchar_t *out_text = g_new0(wchar_t, (gsize)out_len + 1);
            GetWindowTextW(s->input, in_text, in_len + 1);
            GetWindowTextW(s->output, out_text, out_len + 1);
            SetWindowTextW(s->input, out_text);
            SetWindowTextW(s->output, in_text);
            g_free(in_text);
            g_free(out_text);
            update_preview_fonts(s);
            update_glyph_statuses(s);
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
                    else gtv_ui_toast_show(&s->toast, hwnd, TIMER_CT_TOAST,
                                           ct_tr("Đã sao chép kết quả vào clipboard.", "Copied result to clipboard."),
                                           GTV_UI_TOAST_SUCCESS, 2000);
                    CloseClipboard();
                } else GlobalFree(memory);
            } else {
                gtv_ui_toast_show(&s->toast, hwnd, TIMER_CT_TOAST,
                                  ct_tr("Chưa có kết quả để sao chép.", "No output to copy yet."),
                                  GTV_UI_TOAST_WARNING, 2000);
            }
            return 0;
        } else if (id == CTL_CREATE_FONT) {
            create_font_family(hwnd);
            return 0;
        }
        return 0;
    }
    case WM_CLOSE: DestroyWindow(hwnd); return 0;
    case WM_DESTROY:
        gtv_ui_toast_clear(&s->toast, hwnd, TIMER_CT_TOAST);
        gtv_ui_unregister_themed_window(hwnd);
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
        if (s->library_fonts) g_ptr_array_unref(s->library_fonts);
        if (s->generated_families) g_hash_table_unref(s->generated_families);
        if (s->missing_glyph_cache) g_hash_table_unref(s->missing_glyph_cache);
        g_free(s);
        s_tool = NULL;
        gtv_ui_gdip_release();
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
    HINSTANCE hinst = GetModuleHandleW(NULL);
    WNDCLASSW cls = {0};
    cls.lpfnWndProc = charset_tool_proc;
    cls.hInstance = hinst;
    cls.hIcon = LoadIconW(hinst, MAKEINTRESOURCEW(IDI_APP_ICON));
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
    UINT dpi = gtv_ui_dpi(owner);
    int w = gtv_ui_scale(790, dpi), h = gtv_ui_scale(720, dpi);
    int x = 0, y = 0;
    gtv_ui_center_rect(w, h, &x, &y);
    gunichar2 *wtitle = wide(ct_tr("GoTV - Chuyển mã & Font", "GoTV - Charset & Fonts"));
    HWND hwnd = CreateWindowExW(0, class_name, (LPCWSTR)(wtitle ? wtitle : L"GoTV"),
        WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN, x, y, w, h,
        owner, NULL, cls.hInstance, NULL);
    g_free(wtitle);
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
