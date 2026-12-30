#include "charset_tool.h"

#include "app.h"
#include "engine.h"
#include "font_builder.h"
#include "setup.h"
#include "win_ui.h"

#include <commdlg.h>
#include <glib/gstdio.h>
#include <richedit.h>
#include <shellapi.h>
#include <shlobj.h>
#include <string.h>
#include <wchar.h>

enum {
    CT_TAB_CONVERT = 0,
    CT_TAB_LIBRARY = 1
};

enum {
    HIT_CT_TAB_CONVERT    = HIT_CT_BASE + 1,
    HIT_CT_TAB_LIBRARY    = HIT_CT_BASE + 2,
    HIT_CT_SRC_PILL_BASE  = HIT_CT_BASE + 10, /* + 0..3 */
    HIT_CT_DST_PILL_BASE  = HIT_CT_BASE + 20, /* + 0..3 */
    HIT_CT_SRC_FONT_PICK  = HIT_CT_BASE + 30,
    HIT_CT_DST_FONT_PICK  = HIT_CT_BASE + 31,
    HIT_CT_CREATE_FONT    = HIT_CT_BASE + 32,
    HIT_CT_CONVERT        = HIT_CT_BASE + 33,
    HIT_CT_SWAP           = HIT_CT_BASE + 34,
    HIT_CT_COPY           = HIT_CT_BASE + 35,
    HIT_CT_DD_SEARCH      = HIT_CT_BASE + 40,
    HIT_CT_DD_CLEAR       = HIT_CT_BASE + 41,
    HIT_CT_DD_SCROLLBAR   = HIT_CT_BASE + 42,
    HIT_CT_LIB_INSTALL    = HIT_CT_BASE + 50,
    HIT_CT_LIB_DELETE     = HIT_CT_BASE + 51,
    HIT_CT_LIB_OPEN_DIR   = HIT_CT_BASE + 52,
    HIT_CT_LIB_REFRESH    = HIT_CT_BASE + 53,
    HIT_CT_LIB_SCROLLBAR  = HIT_CT_BASE + 54,
    HIT_CT_LIB_ROW_BASE   = HIT_CT_BASE + 200,  /* + 0..N */
    HIT_CT_DD_ITEM_BASE   = HIT_CT_BASE + 1000  /* + 0..N */
};

typedef struct {
    HWND            parent;
    gboolean        initialized;
    int             active_tab;
    gint            src_charset;
    gint            dst_charset;
    gchar          *src_font_name;
    gchar          *dst_font_name;
    gchar          *src_status;
    gchar          *dst_status;
    HWND            input_hwnd;
    HWND            output_hwnd;
    gboolean        is_richedit;
    HFONT           input_font;
    HFONT           output_font;
    HBRUSH          edit_brush;
    COLORREF        edit_brush_col;
    GKeyFile       *font_config;
    gchar          *font_config_path;
    gchar          *output_font_directory;
    GPtrArray      *private_fonts;       /* gchar* paths */
    GHashTable     *generated_families;  /* lower family -> charset */
    GHashTable     *missing_glyph_cache; /* "font|charset" -> gint */
    GPtrArray      *font_names;          /* sorted gchar* system + private font families */
    GPtrArray      *library_fonts;       /* GtvGeneratedFont* */
    GtvUiScrollList lib_list;
    GtvUiDropdown   font_dd;
    int             font_dd_target;      /* 0 = source, 1 = target */
    GtvUiToast      toast;
} CharsetPane;

static CharsetPane s_ct = {0};

static const gchar *s_charset_names[4] = { "Unicode", "TCVN3 (ABC)", "VNI Windows", "VIQR" };
static const gchar *s_font_keys[4]     = { "unicode", "tcvn3", "vni", "viqr" };

static const char *ct_tr(const char *vi, const char *en) {
    return gtv_i18n_s(g_app.config.ui_lang, vi, en);
}

static gunichar2 *ct_wide(const gchar *text) {
    return g_utf8_to_utf16(text ? text : "", -1, NULL, NULL, NULL);
}

static void show_tool_error(HWND hwnd, const gchar *message) {
    gunichar2 *text = ct_wide(message);
    MessageBoxW(hwnd, (LPCWSTR)text, L"GoTV", MB_OK | MB_ICONERROR);
    g_free(text);
}

/* ---- System & private font enumeration ---- */
typedef struct {
    GHashTable *seen;
    GPtrArray  *names;
} FontEnumCtx;

static BOOL CALLBACK enum_font_cb(const LOGFONTW *lf, const TEXTMETRICW *tm,
                                  DWORD type, LPARAM data) {
    (void)tm;
    (void)type;
    FontEnumCtx *ctx = (FontEnumCtx *)data;
    if (!lf->lfFaceName[0] || lf->lfFaceName[0] == L'@') return TRUE;
    gchar *u8 = g_utf16_to_utf8((const gunichar2 *)lf->lfFaceName, -1, NULL, NULL, NULL);
    if (!u8 || !*u8) { g_free(u8); return TRUE; }
    gchar *low = g_ascii_strdown(u8, -1);
    if (g_hash_table_contains(ctx->seen, low)) {
        g_free(low);
        g_free(u8);
        return TRUE;
    }
    g_hash_table_insert(ctx->seen, low, GINT_TO_POINTER(1));
    g_ptr_array_add(ctx->names, u8);
    return TRUE;
}

static gint cmp_str_ci(gconstpointer a, gconstpointer b) {
    const gchar *sa = *(const gchar * const *)a;
    const gchar *sb = *(const gchar * const *)b;
    return g_ascii_strcasecmp(sa ? sa : "", sb ? sb : "");
}

static void refresh_font_names(CharsetPane *s) {
    if (!s->font_names)
        s->font_names = g_ptr_array_new_with_free_func(g_free);
    else
        g_ptr_array_set_size(s->font_names, 0);

    HDC dc = GetDC(s->parent);
    if (!dc) return;
    FontEnumCtx ctx;
    ctx.seen = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
    ctx.names = s->font_names;
    LOGFONTW query = {0};
    query.lfCharSet = DEFAULT_CHARSET;
    EnumFontFamiliesExW(dc, &query, enum_font_cb, (LPARAM)&ctx, 0);
    ReleaseDC(s->parent, dc);
    g_hash_table_destroy(ctx.seen);
    g_ptr_array_sort(s->font_names, cmp_str_ci);
}

static gchar *resolve_charset_font(CharsetPane *s, gint charset) {
    if (charset < 0 || charset > 3) charset = 0;
    gchar *saved = s->font_config
        ? g_key_file_get_string(s->font_config, "fonts", s_font_keys[charset], NULL)
        : NULL;
    if (saved && *saved && s->font_names) {
        for (guint i = 0; i < s->font_names->len; i++) {
            const gchar *fn = g_ptr_array_index(s->font_names, i);
            if (g_ascii_strcasecmp(fn, saved) == 0) {
                g_free(saved);
                return g_strdup(fn);
            }
        }
    }
    g_free(saved);
    return g_strdup("Segoe UI");
}

static gboolean save_charset_font_name(CharsetPane *s, gint charset, const gchar *name, GError **error) {
    if (!s->font_config || !s->font_config_path || charset < 0 || charset > 3) return FALSE;
    g_key_file_set_string(s->font_config, "fonts", s_font_keys[charset], name ? name : "Segoe UI");
    gsize len = 0;
    gchar *data = g_key_file_to_data(s->font_config, &len, error);
    if (!data) return FALSE;
    gboolean ok = g_file_set_contents(s->font_config_path, data, (gssize)len, error);
    g_free(data);
    return ok;
}

static gboolean save_output_font_directory(CharsetPane *s, const gchar *directory, GError **error) {
    if (!s->font_config || !s->font_config_path) return FALSE;
    g_key_file_set_string(s->font_config, "fonts", "output_directory", directory);
    gsize len = 0;
    gchar *data = g_key_file_to_data(s->font_config, &len, error);
    if (!data) return FALSE;
    gboolean ok = g_file_set_contents(s->font_config_path, data, (gssize)len, error);
    g_free(data);
    return ok;
}

static gchar *default_generated_font_directory(void) {
    gchar *cfg = gtv_app_config_dir();
    if (!cfg) return NULL;
    gchar *dir = g_build_filename(cfg, "fonts", "generated", NULL);
    g_free(cfg);
    return dir;
}

static void load_font_settings(CharsetPane *s) {
    gchar *dir = gtv_app_config_dir();
    if (!dir) return;
    s->font_config_path = g_build_filename(dir, "charset-fonts.ini", NULL);
    g_free(dir);
    s->font_config = g_key_file_new();
    if (g_file_test(s->font_config_path, G_FILE_TEST_EXISTS))
        g_key_file_load_from_file(s->font_config, s->font_config_path,
                                  G_KEY_FILE_KEEP_COMMENTS, NULL);
    s->output_font_directory = g_key_file_get_string(s->font_config, "fonts", "output_directory", NULL);
    if (!s->output_font_directory || !g_path_is_absolute(s->output_font_directory) ||
        !g_file_test(s->output_font_directory, G_FILE_TEST_IS_DIR)) {
        g_clear_pointer(&s->output_font_directory, g_free);
        s->output_font_directory = default_generated_font_directory();
    }
}

static void load_generated_fonts(CharsetPane *s) {
    if (!s->output_font_directory) return;
    GDir *dir = g_dir_open(s->output_font_directory, 0, NULL);
    if (!dir) return;
    const gchar *name;
    while ((name = g_dir_read_name(dir))) {
        gchar *lower = g_ascii_strdown(name, -1);
        gboolean ok = g_str_has_suffix(lower, ".ttf") || g_str_has_suffix(lower, ".otf");
        g_free(lower);
        if (!ok) continue;
        gchar *path = g_build_filename(s->output_font_directory, name, NULL);
        if (!g_file_test(path, G_FILE_TEST_IS_REGULAR)) { g_free(path); continue; }
        GtvGeneratedFont *font = gtv_font_builder_inspect(path, NULL);
        if (!font || font->charset < GTV_CHARSET_TCVN3 || font->charset > GTV_CHARSET_VIQR) {
            if (font) gtv_generated_font_free(font);
            g_free(path);
            continue;
        }
        gunichar2 *wpath = ct_wide(path);
        if (AddFontResourceExW((LPCWSTR)wpath, FR_PRIVATE, NULL)) {
            g_ptr_array_add(s->private_fonts, g_strdup(path));
            g_hash_table_replace(s->generated_families, g_ascii_strdown(font->family, -1),
                                 GINT_TO_POINTER(font->charset));
        }
        g_free(wpath);
        gtv_generated_font_free(font);
        g_free(path);
    }
    g_dir_close(dir);
}

static void reload_library_fonts(CharsetPane *s) {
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
        if (g_file_test(path, G_FILE_TEST_IS_REGULAR)) {
            GtvGeneratedFont *f = gtv_font_builder_inspect(path, NULL);
            if (f) g_ptr_array_add(s->library_fonts, f);
        }
        g_free(path);
    }
    g_dir_close(dir);
    s->lib_list.total = (int)s->library_fonts->len;
    if (s->lib_list.selected >= s->lib_list.total)
        s->lib_list.selected = s->lib_list.total - 1;
    gtv_ui_list_clamp(&s->lib_list);
}

/* ---- Missing glyph check & preview fonts ---- */
static HFONT make_preview_font(const gchar *font_name, gint charset, UINT dpi) {
    LOGFONTW lf = {0};
    lf.lfHeight = -gtv_ui_scale(14, dpi);
    lf.lfWeight = FW_NORMAL;
    /* Legacy TCVN3/VNI fonts do not advertise VIETNAMESE_CHARSET; forcing it
     * makes GDI substitute another face or render garbled glyphs. */
    lf.lfCharSet = (charset == GTV_CHARSET_TCVN3 || charset == GTV_CHARSET_VNI)
        ? ANSI_CHARSET : DEFAULT_CHARSET;
    lf.lfQuality = CLEARTYPE_QUALITY;
    lf.lfPitchAndFamily = DEFAULT_PITCH | FF_SWISS;
    gunichar2 *face = ct_wide((font_name && *font_name) ? font_name : "Segoe UI");
    if (face) {
        lstrcpynW(lf.lfFaceName, (LPCWSTR)face, LF_FACESIZE);
        g_free(face);
    } else {
        lstrcpynW(lf.lfFaceName, L"Segoe UI", LF_FACESIZE);
    }
    return CreateFontIndirectW(&lf);
}

static gint count_missing_glyphs(CharsetPane *s, const gchar *font_name, gint charset) {
    if (!font_name || !*font_name || charset < 0 || charset > GTV_CHARSET_VIQR || charset == GTV_CHARSET_VIQR)
        return 0;
    gchar *key = g_strdup_printf("%s|%d", font_name, charset);
    gpointer cached = NULL;
    if (s->missing_glyph_cache && g_hash_table_lookup_extended(s->missing_glyph_cache, key, NULL, &cached)) {
        g_free(key);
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
    if (sample && s->parent) {
        HDC dc = GetDC(s->parent);
        if (dc) {
            HFONT hf = make_preview_font(font_name, charset, gtv_ui_dpi(s->parent));
            if (hf) {
                HGDIOBJ old = SelectObject(dc, hf);
                int len = (int)wcslen(sample);
                WORD indices[64];
                if (len > 0 && len < 64 &&
                    GetGlyphIndicesW(dc, sample, len, indices, GGI_MARK_NONEXISTING_GLYPHS) != GDI_ERROR) {
                    for (int i = 0; i < len; i++)
                        if (indices[i] == 0xFFFF) missing++;
                }
                SelectObject(dc, old);
                DeleteObject(hf);
            }
            ReleaseDC(s->parent, dc);
        }
    }
    if (s->missing_glyph_cache)
        g_hash_table_replace(s->missing_glyph_cache, key, GINT_TO_POINTER(missing));
    else
        g_free(key);
    return missing;
}

static gchar *format_glyph_status(CharsetPane *s, const gchar *font_name, gint charset) {
    gint missing = count_missing_glyphs(s, font_name, charset);
    gchar *low = g_ascii_strdown(font_name ? font_name : "", -1);
    gboolean is_gotv = s->generated_families && g_hash_table_contains(s->generated_families, low);
    g_free(low);
    if (missing > 0) {
        return g_strdup_printf(
            ct_tr("\xE2\x9A\xA0 Thiếu %d ký tự cho %s — có thể bấm 'Tạo font'.",
                  "\xE2\x9A\xA0 Missing %d glyphs for %s — try 'Create font'."),
            missing, s_charset_names[charset]);
    }
    if (is_gotv) {
        return g_strdup_printf(
            ct_tr("\xE2\x9C\x93 Font GoTV tương thích %s.", "\xE2\x9C\x93 GoTV generated font for %s."),
            s_charset_names[charset]);
    }
    return g_strdup_printf(
        ct_tr("\xE2\x9C\x93 Hỗ trợ đầy đủ ký tự %s.", "\xE2\x9C\x93 Supports %s glyphs."),
        s_charset_names[charset]);
}

static void apply_richedit_style(HWND hwnd, const gchar *font_name, gint charset) {
    if (!hwnd) return;
    const GtvUiPalette *pal = gtv_ui_palette();
    SendMessageW(hwnd, EM_SETBKGNDCOLOR, 0, (LPARAM)pal->surface_rgb);
    CHARFORMAT2W cf;
    memset(&cf, 0, sizeof(cf));
    cf.cbSize = sizeof(cf);
    cf.dwMask = CFM_COLOR | CFM_FACE | CFM_SIZE | CFM_CHARSET;
    cf.crTextColor = pal->text_primary;
    cf.yHeight = 210; /* 10.5pt */
    cf.bCharSet = (BYTE)((charset == GTV_CHARSET_TCVN3 || charset == GTV_CHARSET_VNI)
                         ? ANSI_CHARSET : DEFAULT_CHARSET);
    gunichar2 *face = ct_wide((font_name && *font_name) ? font_name : "Segoe UI");
    if (face) {
        lstrcpynW(cf.szFaceName, (LPCWSTR)face, LF_FACESIZE);
        g_free(face);
    } else {
        lstrcpynW(cf.szFaceName, L"Segoe UI", LF_FACESIZE);
    }
    SendMessageW(hwnd, EM_SETCHARFORMAT, SCF_DEFAULT, (LPARAM)&cf);
    SendMessageW(hwnd, EM_SETCHARFORMAT, SCF_ALL, (LPARAM)&cf);
}

static void update_preview_fonts_and_status(CharsetPane *s) {
    if (!s->parent) return;
    UINT dpi = gtv_ui_dpi(s->parent);
    if (s->input_hwnd) {
        if (s->is_richedit) {
            apply_richedit_style(s->input_hwnd, s->src_font_name, s->src_charset);
        } else {
            HFONT hf = make_preview_font(s->src_font_name, s->src_charset, dpi);
            if (hf) {
                HFONT old = s->input_font;
                s->input_font = hf;
                SendMessageW(s->input_hwnd, WM_SETFONT, (WPARAM)hf, TRUE);
                if (old) DeleteObject(old);
            }
        }
    }
    if (s->output_hwnd) {
        if (s->is_richedit) {
            apply_richedit_style(s->output_hwnd, s->dst_font_name, s->dst_charset);
        } else {
            HFONT hf = make_preview_font(s->dst_font_name, s->dst_charset, dpi);
            if (hf) {
                HFONT old = s->output_font;
                s->output_font = hf;
                SendMessageW(s->output_hwnd, WM_SETFONT, (WPARAM)hf, TRUE);
                if (old) DeleteObject(old);
            }
        }
    }
    g_free(s->src_status);
    g_free(s->dst_status);
    s->src_status = format_glyph_status(s, s->src_font_name, s->src_charset);
    s->dst_status = format_glyph_status(s, s->dst_font_name, s->dst_charset);
}

/* ---- File / folder dialogs & font creation ---- */
static GPtrArray *choose_font_files(HWND owner, GError **error) {
    static const wchar_t filter[] = L"Font files (*.ttf;*.otf)\0*.ttf;*.otf\0\0";
    gunichar2 *title = ct_wide(ct_tr("Chọn các biến thể font cùng family", "Select font files in the same family"));
    gunichar2 *buffer = g_new0(gunichar2, 32768);
    OPENFILENAMEW dlg = {0};
    dlg.lStructSize = sizeof(dlg);
    dlg.hwndOwner = owner;
    dlg.lpstrFilter = filter;
    dlg.lpstrFile = (LPWSTR)buffer;
    dlg.nMaxFile = 32768;
    dlg.lpstrTitle = (LPCWSTR)title;
    dlg.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR |
                OFN_ALLOWMULTISELECT | OFN_EXPLORER;
    if (!GetOpenFileNameW(&dlg)) {
        DWORD code = CommDlgExtendedError();
        if (code)
            g_set_error(error, G_FILE_ERROR, G_FILE_ERROR_FAILED,
                        "Không mở được hộp thoại chọn font (mã lỗi %lu).", (gulong)code);
        g_free(buffer);
        g_free(title);
        return NULL;
    }
    GPtrArray *paths = g_ptr_array_new_with_free_func(g_free);
    gsize first_len = wcsnlen((const wchar_t *)buffer, 32768);
    if (!first_len || first_len == 32768) {
        g_ptr_array_unref(paths);
        paths = NULL;
    } else if (first_len + 1 >= 32768 || buffer[first_len + 1] == 0) {
        gchar *p = g_utf16_to_utf8(buffer, (glong)first_len, NULL, NULL, NULL);
        if (p) g_ptr_array_add(paths, p);
    } else {
        gchar *dir = g_utf16_to_utf8(buffer, (glong)first_len, NULL, NULL, NULL);
        if (dir) {
            gsize off = first_len + 1;
            while (off < 32768 && buffer[off]) {
                gsize nlen = wcsnlen((const wchar_t *)buffer + off, 32768 - off);
                if (!nlen || off + nlen >= 32768) break;
                gchar *name = g_utf16_to_utf8(buffer + off, (glong)nlen, NULL, NULL, NULL);
                if (name) {
                    g_ptr_array_add(paths, g_build_filename(dir, name, NULL));
                    g_free(name);
                }
                off += nlen + 1;
            }
            g_free(dir);
        }
    }
    g_free(buffer);
    g_free(title);
    return paths;
}

static int CALLBACK output_folder_cb(HWND dialog, UINT message, LPARAM param, LPARAM data) {
    (void)param;
    if (message == BFFM_INITIALIZED && data)
        SendMessageW(dialog, BFFM_SETSELECTIONW, TRUE, data);
    return 0;
}

static gchar *choose_output_font_directory(HWND owner, const gchar *initial) {
    gunichar2 *title = ct_wide(ct_tr("Chọn thư mục lưu các font được tạo", "Choose output folder for generated fonts"));
    gunichar2 *init_w = initial ? ct_wide(initial) : NULL;
    BROWSEINFOW bi = {0};
    bi.hwndOwner = owner;
    bi.lpszTitle = (LPCWSTR)title;
    bi.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE | BIF_EDITBOX;
    bi.lpfn = output_folder_cb;
    bi.lParam = (LPARAM)init_w;
    PIDLIST_ABSOLUTE folder = SHBrowseForFolderW(&bi);
    g_free(init_w);
    g_free(title);
    if (!folder) return NULL;
    gunichar2 *path = g_new0(gunichar2, 32768);
    gchar *dir = NULL;
    if (SHGetPathFromIDListW(folder, (LPWSTR)path))
        dir = g_utf16_to_utf8(path, -1, NULL, NULL, NULL);
    g_free(path);
    CoTaskMemFree(folder);
    return dir;
}

static void create_font_family(HWND parent, CharsetPane *s) {
    GError *error = NULL;
    GPtrArray *src_paths = choose_font_files(parent, &error);
    if (!src_paths) {
        if (error) { show_tool_error(parent, error->message); g_clear_error(&error); }
        return;
    }
    if (src_paths->len == 0) {
        g_ptr_array_unref(src_paths);
        return;
    }
    if (s->dst_charset <= GTV_CHARSET_UNICODE || s->dst_charset > GTV_CHARSET_VIQR) {
        gtv_ui_toast_show(&s->toast, parent, TIMER_CT_TOAST,
                          ct_tr("Chọn bảng mã đích TCVN3, VNI Windows hoặc VIQR trước khi tạo font.",
                                "Select TCVN3, VNI Windows, or VIQR as target charset first."),
                          GTV_UI_TOAST_WARNING, 3200);
        g_ptr_array_unref(src_paths);
        return;
    }
    gchar *out_dir = choose_output_font_directory(parent, s->output_font_directory);
    if (!out_dir) {
        g_ptr_array_unref(src_paths);
        return;
    }
    save_output_font_directory(s, out_dir, NULL);
    g_free(s->output_font_directory);
    s->output_font_directory = g_strdup(out_dir);

    const gchar **paths = g_new(const gchar *, src_paths->len);
    for (guint i = 0; i < src_paths->len; i++)
        paths[i] = g_ptr_array_index(src_paths, i);
    GPtrArray *generated = gtv_font_builder_generate_variants(
        paths, src_paths->len, out_dir, s->dst_charset, &error);
    g_free(paths);
    g_ptr_array_unref(src_paths);
    if (!generated) {
        gtv_ui_toast_show(&s->toast, parent, TIMER_CT_TOAST,
                          error ? error->message : ct_tr("Không tạo được font.", "Failed to generate font."),
                          GTV_UI_TOAST_ERROR, 3500);
        g_clear_error(&error);
        g_free(out_dir);
        return;
    }
    for (guint i = 0; i < generated->len; i++) {
        GtvGeneratedFont *font = g_ptr_array_index(generated, i);
        gunichar2 *wp = ct_wide(font->path);
        if (AddFontResourceExW((LPCWSTR)wp, FR_PRIVATE, NULL)) {
            g_ptr_array_add(s->private_fonts, g_strdup(font->path));
            g_hash_table_replace(s->generated_families, g_ascii_strdown(font->family, -1),
                                 GINT_TO_POINTER(s->dst_charset));
        }
        g_free(wp);
    }
    GtvGeneratedFont *first = g_ptr_array_index(generated, 0);
    if (s->missing_glyph_cache)
        g_hash_table_remove_all(s->missing_glyph_cache);
    refresh_font_names(s);
    g_free(s->dst_font_name);
    s->dst_font_name = g_strdup(first->family);
    save_charset_font_name(s, s->dst_charset, s->dst_font_name, NULL);
    update_preview_fonts_and_status(s);
    reload_library_fonts(s);

    gchar *msg = g_strdup_printf(
        ct_tr("Đã tạo %u biến thể trong family %s.", "Generated %u variants in family %s."),
        generated->len, first->family);
    gtv_ui_toast_show(&s->toast, parent, TIMER_CT_TOAST, msg, GTV_UI_TOAST_SUCCESS, 3000);
    g_free(msg);
    g_ptr_array_unref(generated);
    g_free(out_dir);
    InvalidateRect(parent, NULL, FALSE);
}

/* ---- Child EDIT lifecycle ---- */
static void ensure_edits(CharsetPane *s, HWND parent) {
    static gboolean msftedit_loaded = FALSE;
    static HMODULE  msftedit_mod = NULL;
    if (!msftedit_loaded) {
        msftedit_loaded = TRUE;
        msftedit_mod = LoadLibraryW(L"Msftedit.dll");
    }
    const wchar_t *cls = msftedit_mod ? L"RICHEDIT50W" : L"EDIT";
    s->is_richedit = (msftedit_mod != NULL);

    if (!s->input_hwnd) {
        /* RichEdit 5.0 (Msftedit.dll) is natively TSF-aware and UTF-16 Unicode.
         * Plain Win32 EDIT uses CUAS ANSI bridging on non-Vietnamese locales,
         * which corrupts Vietnamese (ơ->o, đ->d, ạ->?) and reverses words. */
        s->input_hwnd = CreateWindowExW(
            0, cls, L"",
            WS_CHILD | ES_MULTILINE | ES_AUTOVSCROLL | ES_WANTRETURN | ES_NOHIDESEL | WS_VSCROLL,
            0, 0, 100, 60, parent, (HMENU)(UINT_PTR)IDC_CT_INPUT_EDIT,
            GetModuleHandleW(NULL), NULL);
        if (s->is_richedit) {
            SendMessageW(s->input_hwnd, EM_SETTEXTMODE, TM_PLAINTEXT, 0);
            SendMessageW(s->input_hwnd, EM_SETEVENTMASK, 0, ENM_CHANGE);
        }
        gtv_ui_apply_control_theme(s->input_hwnd);
    }
    if (!s->output_hwnd) {
        s->output_hwnd = CreateWindowExW(
            0, cls, L"",
            WS_CHILD | ES_MULTILINE | ES_AUTOVSCROLL | ES_READONLY | WS_VSCROLL,
            0, 0, 100, 60, parent, (HMENU)(UINT_PTR)IDC_CT_OUTPUT_EDIT,
            GetModuleHandleW(NULL), NULL);
        if (s->is_richedit) {
            SendMessageW(s->output_hwnd, EM_SETTEXTMODE, TM_PLAINTEXT, 0);
        }
        gtv_ui_apply_control_theme(s->output_hwnd);
    }
    if ((!s->is_richedit && (!s->input_font || !s->output_font)) || !s->src_status)
        update_preview_fonts_and_status(s);
}

static void convert_input_to_output(CharsetPane *s, HWND parent, gboolean show_toast) {
    if (!s->input_hwnd || !s->output_hwnd) return;
    gint len = GetWindowTextLengthW(s->input_hwnd);
    if (len == 0) {
        SetWindowTextW(s->output_hwnd, L"");
        return;
    }
    wchar_t *in_w = g_new0(wchar_t, (gsize)len + 1);
    GetWindowTextW(s->input_hwnd, in_w, len + 1);
    gchar *u8 = g_utf16_to_utf8((const gunichar2 *)in_w, len, NULL, NULL, NULL);
    g_free(in_w);
    if (!u8) {
        if (show_toast)
            gtv_ui_toast_show(&s->toast, parent, TIMER_CT_TOAST,
                              ct_tr("Văn bản nguồn không hợp lệ.", "Invalid source text."),
                              GTV_UI_TOAST_ERROR, 2500);
        return;
    }
    gchar *conv = gtv_charset_convert_between_utf8(u8, s->src_charset, s->dst_charset);
    g_free(u8);
    if (!conv) {
        if (show_toast)
            gtv_ui_toast_show(&s->toast, parent, TIMER_CT_TOAST,
                              ct_tr("Không thể chuyển đổi văn bản.", "Could not convert text."),
                              GTV_UI_TOAST_ERROR, 2500);
        return;
    }
    gunichar2 *out_w = ct_wide(conv);
    g_free(conv);
    if (out_w) {
        SetWindowTextW(s->output_hwnd, (LPCWSTR)out_w);
        if (s->is_richedit)
            apply_richedit_style(s->output_hwnd, s->dst_font_name, s->dst_charset);
        g_free(out_w);
    }
    if (show_toast)
        gtv_ui_toast_show(&s->toast, parent, TIMER_CT_TOAST,
                          ct_tr("Đã chuyển đổi văn bản.", "Text converted."),
                          GTV_UI_TOAST_SUCCESS, 2000);
}

static void position_edit_if_changed(HWND edit, HWND parent, RECT rc) {
    RECT cur = {0};
    GetWindowRect(edit, &cur);
    MapWindowPoints(NULL, parent, (LPPOINT)&cur, 2);
    if (!EqualRect(&cur, &rc)) {
        SetWindowPos(edit, NULL, rc.left, rc.top,
                     rc.right - rc.left, rc.bottom - rc.top,
                     SWP_NOZORDER | SWP_NOACTIVATE);
    }
}

static void sync_edits_visibility(CharsetPane *s, gboolean visible, RECT in_rc, RECT out_rc) {
    if (!s->input_hwnd || !s->output_hwnd) return;
    if (!visible || s->font_dd.open) {
        if (IsWindowVisible(s->input_hwnd)) ShowWindow(s->input_hwnd, SW_HIDE);
        if (IsWindowVisible(s->output_hwnd)) ShowWindow(s->output_hwnd, SW_HIDE);
        return;
    }
    position_edit_if_changed(s->input_hwnd, s->parent, in_rc);
    position_edit_if_changed(s->output_hwnd, s->parent, out_rc);
    if (!IsWindowVisible(s->input_hwnd)) ShowWindow(s->input_hwnd, SW_SHOWNA);
    if (!IsWindowVisible(s->output_hwnd)) ShowWindow(s->output_hwnd, SW_SHOWNA);
}

/* ---- Public lifecycle ---- */
void gtv_charset_pane_init(HWND parent) {
    if (s_ct.initialized) {
        s_ct.parent = parent;
        return;
    }
    memset(&s_ct, 0, sizeof(s_ct));
    s_ct.parent = parent;
    s_ct.initialized = TRUE;
    s_ct.active_tab = CT_TAB_CONVERT;
    s_ct.src_charset = GTV_CHARSET_UNICODE;
    s_ct.dst_charset = GTV_CHARSET_TCVN3;
    s_ct.private_fonts = g_ptr_array_new_with_free_func(g_free);
    s_ct.generated_families = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
    s_ct.missing_glyph_cache = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
    gtv_ui_list_reset(&s_ct.lib_list);
    gtv_ui_dropdown_init(&s_ct.font_dd, IDC_CT_FONT_SEARCH);

    load_font_settings(&s_ct);
    load_generated_fonts(&s_ct);
    refresh_font_names(&s_ct);
    s_ct.src_font_name = resolve_charset_font(&s_ct, s_ct.src_charset);
    s_ct.dst_font_name = resolve_charset_font(&s_ct, s_ct.dst_charset);
    reload_library_fonts(&s_ct);
    ensure_edits(&s_ct, parent);
    update_preview_fonts_and_status(&s_ct);
}

void gtv_charset_pane_hide(HWND parent) {
    if (!s_ct.initialized) return;
    if (s_ct.font_dd.open) gtv_ui_dropdown_close(&s_ct.font_dd, parent);
    if (s_ct.input_hwnd && IsWindowVisible(s_ct.input_hwnd)) ShowWindow(s_ct.input_hwnd, SW_HIDE);
    if (s_ct.output_hwnd && IsWindowVisible(s_ct.output_hwnd)) ShowWindow(s_ct.output_hwnd, SW_HIDE);
}

void gtv_charset_pane_theme_changed(HWND parent) {
    (void)parent;
    if (!s_ct.initialized) return;
    if (s_ct.edit_brush) { DeleteObject(s_ct.edit_brush); s_ct.edit_brush = NULL; }
    if (s_ct.input_hwnd) {
        gtv_ui_apply_control_theme(s_ct.input_hwnd);
        if (s_ct.is_richedit) apply_richedit_style(s_ct.input_hwnd, s_ct.src_font_name, s_ct.src_charset);
        InvalidateRect(s_ct.input_hwnd, NULL, TRUE);
    }
    if (s_ct.output_hwnd) {
        gtv_ui_apply_control_theme(s_ct.output_hwnd);
        if (s_ct.is_richedit) apply_richedit_style(s_ct.output_hwnd, s_ct.dst_font_name, s_ct.dst_charset);
        InvalidateRect(s_ct.output_hwnd, NULL, TRUE);
    }
}

void gtv_charset_pane_destroy(HWND parent) {
    if (!s_ct.initialized) return;
    gtv_ui_toast_clear(&s_ct.toast, parent, TIMER_CT_TOAST);
    gtv_ui_dropdown_destroy(&s_ct.font_dd);
    if (s_ct.private_fonts) {
        for (guint i = 0; i < s_ct.private_fonts->len; i++) {
            gunichar2 *wp = ct_wide(g_ptr_array_index(s_ct.private_fonts, i));
            RemoveFontResourceExW((LPCWSTR)wp, FR_PRIVATE, NULL);
            g_free(wp);
        }
        g_ptr_array_unref(s_ct.private_fonts);
    }
    if (s_ct.input_font) DeleteObject(s_ct.input_font);
    if (s_ct.output_font) DeleteObject(s_ct.output_font);
    if (s_ct.edit_brush) DeleteObject(s_ct.edit_brush);
    if (s_ct.font_config) g_key_file_unref(s_ct.font_config);
    g_free(s_ct.font_config_path);
    g_free(s_ct.output_font_directory);
    g_free(s_ct.src_font_name);
    g_free(s_ct.dst_font_name);
    g_free(s_ct.src_status);
    g_free(s_ct.dst_status);
    if (s_ct.generated_families) g_hash_table_unref(s_ct.generated_families);
    if (s_ct.missing_glyph_cache) g_hash_table_unref(s_ct.missing_glyph_cache);
    if (s_ct.font_names) g_ptr_array_unref(s_ct.font_names);
    if (s_ct.library_fonts) g_ptr_array_unref(s_ct.library_fonts);
    memset(&s_ct, 0, sizeof(s_ct));
}

/* ---- Painting with 100% shared win_ui components ---- */
static gboolean font_matches_query(const gchar *name, const char *q) {
    if (!name) return FALSE;
    if (!q || !*q) return TRUE;
    gchar *nl = g_utf8_strdown(name, -1);
    gchar *ql = g_utf8_strdown(q, -1);
    gboolean ok = (strstr(nl, ql) != NULL);
    g_free(nl);
    g_free(ql);
    return ok;
}

static void draw_charset_row_card(GpGraphics *g, HDC mem, const GtvUiPalette *pal,
                                  GtvUiHitList *hits, int hover_id,
                                  int x, int y, int w, int h,
                                  const char *title, const char *font_lbl,
                                  gint sel_charset, int pill_base_id,
                                  const char *font_name, int font_pick_id,
                                  const char *status_text, RECT *out_pick_rc,
                                  HFONT f_sub, HFONT f_btn, UINT dpi) {
    gtv_ui_draw_card(g, pal, x, y, w, h, dpi);
    int pad = gtv_ui_scale(12, dpi);
    int gap = gtv_ui_scale(6, dpi);
    int left_w = (w - pad * 2 - gap) * 60 / 100;
    int right_x = x + pad + left_w + gap;
    int right_w = x + w - pad - right_x;

    RECT l1 = { x + pad, y + gtv_ui_scale(6, dpi), x + pad + left_w, y + gtv_ui_scale(22, dpi) };
    RECT l2 = { right_x, y + gtv_ui_scale(6, dpi), right_x + right_w, y + gtv_ui_scale(22, dpi) };
    gtv_ui_draw_text_u8(mem, title, &l1, pal->text_secondary, f_sub, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    gtv_ui_draw_text_u8(mem, font_lbl, &l2, pal->text_secondary, f_sub, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

    int py = y + gtv_ui_scale(25, dpi);
    int ph = gtv_ui_scale(26, dpi);
    int pgap = gtv_ui_scale(4, dpi);
    int pw = (left_w - pgap * 3) / 4;
    for (int i = 0; i < 4; i++) {
        int id = pill_base_id + i;
        RECT prc = { x + pad + i * (pw + pgap), py, x + pad + i * (pw + pgap) + pw, py + ph };
        gtv_ui_draw_button(g, mem, pal, prc, s_charset_names[i],
                           sel_charset == i, hover_id == id, TRUE, f_sub, dpi);
        gtv_ui_hit_push(hits, prc, id, TRUE);
    }

    RECT frc = { right_x, py, right_x + right_w, py + ph };
    if (out_pick_rc) *out_pick_rc = frc;
    gchar *flbl = g_strdup_printf("%s  \xE2\x96\xBE", font_name ? font_name : "Segoe UI");
    gtv_ui_draw_button(g, mem, pal, frc, flbl, FALSE, hover_id == font_pick_id, TRUE, f_btn, dpi);
    gtv_ui_hit_push(hits, frc, font_pick_id, TRUE);
    g_free(flbl);

    if (status_text && *status_text) {
        RECT src = { x + pad, y + gtv_ui_scale(54, dpi), x + w - pad, y + h - gtv_ui_scale(4, dpi) };
        gtv_ui_draw_text_u8(mem, status_text, &src, pal->text_muted, f_sub,
                            DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
    }
}

void gtv_charset_pane_paint(HWND parent, GpGraphics *g, HDC mem,
                            const GtvUiPalette *pal, GtvUiHitList *hits,
                            int hover_id, RECT area,
                            HFONT f_card, HFONT f_sub, HFONT f_btn, HFONT f_nav,
                            UINT dpi) {
    if (!s_ct.initialized) gtv_charset_pane_init(parent);
    ensure_edits(&s_ct, parent);

    int x = area.left;
    int y = area.top;
    int w = area.right - area.left;
    int bottom = area.bottom;
    int gap = gtv_ui_scale(8, dpi);

    /* Top underline tabs: Convert | Font Library */
    const GtvUiTabItem tabs[2] = {
        { .label = ct_tr("Chuyển mã", "Convert"),          .id = HIT_CT_TAB_CONVERT },
        { .label = ct_tr("Thư viện font", "Font Library"), .id = HIT_CT_TAB_LIBRARY },
    };
    int tab_h = gtv_ui_scale(32, dpi);
    RECT tab_rc = { x, y, x + gtv_ui_scale(260, dpi), y + tab_h };
    gtv_ui_draw_tabs(g, mem, pal, hits, tab_rc, tabs, 2,
                     s_ct.active_tab, hover_id, GTV_UI_TABS_UNDERLINE, f_card, dpi);
    y += tab_h + gtv_ui_scale(10, dpi);

    int btn_h = gtv_ui_scale(30, dpi);
    int btn_y = bottom - btn_h;
    int toast_h = gtv_ui_scale(26, dpi);
    int toast_y = btn_y - toast_h - gtv_ui_scale(6, dpi);

    if (s_ct.active_tab == CT_TAB_CONVERT) {
        int card_h = gtv_ui_scale(74, dpi);
        RECT src_pick_rc = {0}, dst_pick_rc = {0};
        draw_charset_row_card(g, mem, pal, hits, hover_id, x, y, w, card_h,
                              ct_tr("Bảng mã nguồn", "Source charset"),
                              ct_tr("Font nguồn", "Source font"),
                              s_ct.src_charset, HIT_CT_SRC_PILL_BASE,
                              s_ct.src_font_name, HIT_CT_SRC_FONT_PICK,
                              s_ct.src_status, &src_pick_rc, f_sub, f_sub, dpi);
        y += card_h + gap;

        draw_charset_row_card(g, mem, pal, hits, hover_id, x, y, w, card_h,
                              ct_tr("Bảng mã đích", "Target charset"),
                              ct_tr("Font đích", "Target font"),
                              s_ct.dst_charset, HIT_CT_DST_PILL_BASE,
                              s_ct.dst_font_name, HIT_CT_DST_FONT_PICK,
                              s_ct.dst_status, &dst_pick_rc, f_sub, f_sub, dpi);
        y += card_h + gap;

        /* Two side-by-side cards for Input and Output textboxes */
        int ed_area_h = (s_ct.toast.visible ? toast_y : btn_y) - gtv_ui_scale(8, dpi) - y;
        if (ed_area_h < gtv_ui_scale(100, dpi)) ed_area_h = gtv_ui_scale(100, dpi);
        int half_w = (w - gap) / 2;
        int lbl_h = gtv_ui_scale(20, dpi);
        int epad = gtv_ui_scale(8, dpi);

        gtv_ui_draw_card(g, pal, x, y, half_w, ed_area_h, dpi);
        gtv_ui_draw_card(g, pal, x + half_w + gap, y, w - half_w - gap, ed_area_h, dpi);
        RECT in_lbl = { x + epad, y + gtv_ui_scale(4, dpi), x + half_w - epad, y + lbl_h + gtv_ui_scale(4, dpi) };
        RECT out_lbl = { x + half_w + gap + epad, y + gtv_ui_scale(4, dpi), x + w - epad, y + lbl_h + gtv_ui_scale(4, dpi) };
        gtv_ui_draw_text_u8(mem, ct_tr("Văn bản nguồn", "Source text"), &in_lbl, pal->text_secondary, f_sub, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        gtv_ui_draw_text_u8(mem, ct_tr("Kết quả", "Converted result"), &out_lbl, pal->text_secondary, f_sub, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

        RECT in_rc = { x + epad, y + lbl_h + gtv_ui_scale(6, dpi), x + half_w - epad, y + ed_area_h - epad };
        RECT out_rc = { x + half_w + gap + epad, y + lbl_h + gtv_ui_scale(6, dpi), x + w - epad, y + ed_area_h - epad };
        sync_edits_visibility(&s_ct, TRUE, in_rc, out_rc);

        /* Action buttons */
        struct { int id; const char *vi; const char *en; gboolean primary; } act[4] = {
            { HIT_CT_CREATE_FONT, "Tạo font",   "Create font", FALSE },
            { HIT_CT_CONVERT,     "Chuyển đổi", "Convert",     TRUE  },
            { HIT_CT_SWAP,        "Đổi chiều",  "Swap",        FALSE },
            { HIT_CT_COPY,        "Sao chép",   "Copy",        FALSE },
        };
        int bw = (w - gap * 3) / 4;
        for (int i = 0; i < 4; i++) {
            RECT brc = { x + i * (bw + gap), btn_y, x + i * (bw + gap) + bw, btn_y + btn_h };
            gtv_ui_draw_button(g, mem, pal, brc, ct_tr(act[i].vi, act[i].en),
                               act[i].primary, hover_id == act[i].id, TRUE, f_btn, dpi);
            gtv_ui_hit_push(hits, brc, act[i].id, TRUE);
        }

        /* Floating searchable font dropdown */
        if (s_ct.font_dd.open && s_ct.font_names && s_ct.font_names->len > 0) {
            s_ct.font_dd.anchor_rc = (s_ct.font_dd_target == 0) ? src_pick_rc : dst_pick_rc;
            int *matched = g_new(int, s_ct.font_names->len);
            int n_match = 0;
            for (guint i = 0; i < s_ct.font_names->len; i++) {
                const gchar *fn = g_ptr_array_index(s_ct.font_names, i);
                if (font_matches_query(fn, s_ct.font_dd.query))
                    matched[n_match++] = (int)i;
            }
            s_ct.font_dd.list.total = n_match;

            int d_row = gtv_ui_scale(26, dpi);
            int d_srch_h = gtv_ui_scale(28, dpi);
            int d_pad = gtv_ui_scale(6, dpi);
            int d_gap = gtv_ui_scale(4, dpi);
            int max_vis = 8;
            int vis = n_match > 0 ? (n_match < max_vis ? n_match : max_vis) : 1;
            int d_w = gtv_ui_scale(260, dpi);
            if (d_w > w) d_w = w;
            int d_x = s_ct.font_dd.anchor_rc.right - d_w;
            if (d_x < x) d_x = x;
            int d_y = s_ct.font_dd.anchor_rc.bottom + gtv_ui_scale(4, dpi);
            int d_h = d_pad * 2 + d_srch_h + d_gap + vis * d_row;
            if (d_y + d_h > bottom - gtv_ui_scale(6, dpi))
                d_h = bottom - gtv_ui_scale(6, dpi) - d_y;
            vis = (d_h - d_pad * 2 - d_srch_h - d_gap) / d_row;
            if (vis < 1) vis = 1;
            s_ct.font_dd.list.visible_rows = vis;
            gtv_ui_list_clamp(&s_ct.font_dd.list);

            SetRect(&s_ct.font_dd.drop_rc, d_x, d_y, d_x + d_w, d_y + d_h);
            gtv_ui_fill_round_rect(g, (REAL)d_x, (REAL)d_y, (REAL)d_w, (REAL)d_h,
                                   (REAL)gtv_ui_scale(GTV_UI_RADIUS_DROPDOWN, dpi),
                                   pal->card, pal->accent_border);

            RECT srch_rc = { d_x + d_pad, d_y + d_pad, d_x + d_w - d_pad, d_y + d_pad + d_srch_h };
            gtv_ui_fill_round_rect(g, (REAL)srch_rc.left, (REAL)srch_rc.top,
                                   (REAL)(srch_rc.right - srch_rc.left), (REAL)d_srch_h,
                                   (REAL)gtv_ui_scale(GTV_UI_RADIUS_BTN, dpi), pal->bg, pal->accent_border);
            gtv_ui_hit_push(hits, srch_rc, HIT_CT_DD_SEARCH, TRUE);
            gtv_ui_dropdown_sync_edit(&s_ct.font_dd, parent, &srch_rc,
                                      ct_tr("Gõ để tìm font...", "Type to search fonts..."), dpi);

            if (s_ct.font_dd.query[0]) {
                RECT clr_rc = { srch_rc.right - gtv_ui_scale(24, dpi), srch_rc.top,
                                srch_rc.right - gtv_ui_scale(2, dpi), srch_rc.bottom };
                gtv_ui_draw_text_u8(mem, "\xC3\x97", &clr_rc,
                                    (hover_id == HIT_CT_DD_CLEAR) ? pal->text_primary : pal->text_muted,
                                    f_card, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
                gtv_ui_hit_push(hits, clr_rc, HIT_CT_DD_CLEAR, TRUE);
            }

            int list_y = d_y + d_pad + d_srch_h + d_gap;
            RECT sb_area = { d_x, list_y, d_x + d_w - d_pad, list_y + vis * d_row };
            int sb_res = gtv_ui_list_draw_scrollbar(g, pal, &s_ct.font_dd.list, hits,
                                                    HIT_CT_DD_SCROLLBAR, hover_id, sb_area, dpi);
            const char *cur_font = (s_ct.font_dd_target == 0) ? s_ct.src_font_name : s_ct.dst_font_name;

            if (n_match == 0) {
                RECT erc = { d_x + d_pad + gtv_ui_scale(8, dpi), list_y, d_x + d_w - d_pad, list_y + d_row };
                gtv_ui_draw_text_u8(mem, ct_tr("Không tìm thấy font", "No matching fonts"),
                                    &erc, pal->text_muted, f_sub, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
            } else {
                for (int r = 0; r < vis && (s_ct.font_dd.list.scroll_pos + r) < n_match; r++) {
                    int idx = matched[s_ct.font_dd.list.scroll_pos + r];
                    const gchar *fn = g_ptr_array_index(s_ct.font_names, (guint)idx);
                    int hid = HIT_CT_DD_ITEM_BASE + idx;
                    int iy = list_y + r * d_row;
                    RECT ir = { d_x + d_pad, iy, d_x + d_w - d_pad - sb_res, iy + d_row };
                    gboolean is_sel = (cur_font && g_ascii_strcasecmp(cur_font, fn) == 0);
                    gtv_ui_list_draw_row_bg(g, pal, ir, is_sel, hover_id == hid, dpi);
                    RECT trc = { ir.left + gtv_ui_scale(8, dpi), iy, ir.right - gtv_ui_scale(8, dpi), iy + d_row };
                    gtv_ui_draw_text_u8(mem, fn, &trc, pal->text_primary, f_nav,
                                        DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
                    gtv_ui_hit_push(hits, ir, hid, TRUE);
                }
            }
            g_free(matched);
        } else {
            SetRectEmpty(&s_ct.font_dd.drop_rc);
            gtv_ui_dropdown_sync_edit(&s_ct.font_dd, parent, NULL, NULL, dpi);
        }
    } else {
        /* Tab 1: Font Library */
        RECT empty = {0};
        sync_edits_visibility(&s_ct, FALSE, empty, empty);
        gtv_ui_dropdown_sync_edit(&s_ct.font_dd, parent, NULL, NULL, dpi);

        gchar *dir_lbl = g_strdup_printf("%s: %s",
            ct_tr("Thư mục font GoTV", "GoTV font folder"),
            s_ct.output_font_directory ? s_ct.output_font_directory : "");
        RECT drc = { x, y, x + w, y + gtv_ui_scale(20, dpi) };
        gtv_ui_draw_text_u8(mem, dir_lbl, &drc, pal->text_secondary, f_sub,
                            DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
        g_free(dir_lbl);
        y += gtv_ui_scale(26, dpi);

        int list_h = (s_ct.toast.visible ? toast_y : btn_y) - gtv_ui_scale(10, dpi) - y;
        if (list_h < gtv_ui_scale(120, dpi)) list_h = gtv_ui_scale(120, dpi);
        gtv_ui_draw_card(g, pal, x, y, w, list_h, dpi);

        int hdr_h = gtv_ui_scale(28, dpi);
        int col1 = w * 44 / 100;
        int col2 = w * 26 / 100;
        RECT h1 = { x + gtv_ui_scale(12, dpi), y + gtv_ui_scale(4, dpi), x + col1, y + hdr_h };
        RECT h2 = { x + col1 + gtv_ui_scale(8, dpi), y + gtv_ui_scale(4, dpi), x + col1 + col2, y + hdr_h };
        RECT h3 = { x + col1 + col2 + gtv_ui_scale(8, dpi), y + gtv_ui_scale(4, dpi), x + w - gtv_ui_scale(12, dpi), y + hdr_h };
        gtv_ui_draw_text_u8(mem, ct_tr("Tên Family", "Family"), &h1, pal->text_secondary, f_card, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        gtv_ui_draw_text_u8(mem, ct_tr("Kiểu", "Style"), &h2, pal->text_secondary, f_card, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        gtv_ui_draw_text_u8(mem, ct_tr("Bảng mã", "Charset"), &h3, pal->text_secondary, f_card, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        gtv_ui_fill_round_rect(g, (REAL)(x + gtv_ui_scale(10, dpi)), (REAL)(y + hdr_h),
                               (REAL)(w - gtv_ui_scale(20, dpi)), 1.0f, 0.0f, pal->divider, 0);

        int row_h = gtv_ui_scale(28, dpi);
        int ry = y + hdr_h + gtv_ui_scale(6, dpi);
        int body_h = (y + list_h - gtv_ui_scale(8, dpi)) - ry;
        s_ct.lib_list.visible_rows = body_h > 0 ? (body_h / row_h) : 1;
        s_ct.lib_list.total = s_ct.library_fonts ? (int)s_ct.library_fonts->len : 0;
        gtv_ui_list_clamp(&s_ct.lib_list);

        RECT sb_area = { x, ry, x + w - gtv_ui_scale(4, dpi), ry + s_ct.lib_list.visible_rows * row_h };
        int sb_res = gtv_ui_list_draw_scrollbar(g, pal, &s_ct.lib_list, hits,
                                                HIT_CT_LIB_SCROLLBAR, hover_id, sb_area, dpi);

        if (!s_ct.library_fonts || s_ct.library_fonts->len == 0) {
            RECT erc = { x + gtv_ui_scale(12, dpi), ry + gtv_ui_scale(6, dpi), x + w - gtv_ui_scale(12, dpi), ry + row_h + gtv_ui_scale(6, dpi) };
            gtv_ui_draw_text_u8(mem, ct_tr("Chưa có font GoTV nào. Hãy dùng 'Tạo font' ở tab Chuyển mã.",
                                           "No generated fonts yet. Use 'Create font' in the Convert tab."),
                                &erc, pal->text_muted, f_sub, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        } else {
            for (int r = 0; r < s_ct.lib_list.visible_rows && (s_ct.lib_list.scroll_pos + r) < s_ct.lib_list.total; r++) {
                int idx = s_ct.lib_list.scroll_pos + r;
                const GtvGeneratedFont *f = g_ptr_array_index(s_ct.library_fonts, (guint)idx);
                int row_y = ry + r * row_h;
                int hid = HIT_CT_LIB_ROW_BASE + idx;
                RECT rr = { x + gtv_ui_scale(8, dpi), row_y, x + w - gtv_ui_scale(8, dpi) - sb_res, row_y + row_h };
                gtv_ui_list_draw_row_bg(g, pal, rr, idx == s_ct.lib_list.selected, hover_id == hid, dpi);
                RECT c1 = { rr.left + gtv_ui_scale(8, dpi), row_y, x + col1, row_y + row_h };
                RECT c2 = { x + col1 + gtv_ui_scale(8, dpi), row_y, x + col1 + col2, row_y + row_h };
                RECT c3 = { x + col1 + col2 + gtv_ui_scale(8, dpi), row_y, rr.right - gtv_ui_scale(8, dpi), row_y + row_h };
                gtv_ui_draw_text_u8(mem, f->family ? f->family : "", &c1, pal->text_primary, f_nav, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
                gtv_ui_draw_text_u8(mem, f->style ? f->style : "Regular", &c2, pal->text_secondary, f_sub, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
                const char *cs = (f->charset >= 0 && f->charset < 4) ? s_charset_names[f->charset] : "?";
                gtv_ui_draw_text_u8(mem, cs, &c3, pal->text_secondary, f_sub, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
                gtv_ui_hit_push(hits, rr, hid, TRUE);
            }
        }

        gboolean has_sel = (s_ct.library_fonts && s_ct.lib_list.selected >= 0 &&
                            s_ct.lib_list.selected < (int)s_ct.library_fonts->len);
        struct { int id; const char *vi; const char *en; gboolean primary; gboolean enabled; } lib_btns[4] = {
            { HIT_CT_LIB_INSTALL,  "Cài đặt font", "Install font", TRUE,  has_sel },
            { HIT_CT_LIB_DELETE,   "Xoá font",     "Delete",       FALSE, has_sel },
            { HIT_CT_LIB_OPEN_DIR, "Mở thư mục",   "Open folder",  FALSE, TRUE },
            { HIT_CT_LIB_REFRESH,  "Làm mới",      "Refresh",      FALSE, TRUE },
        };
        int bw = (w - gap * 3) / 4;
        for (int i = 0; i < 4; i++) {
            RECT brc = { x + i * (bw + gap), btn_y, x + i * (bw + gap) + bw, btn_y + btn_h };
            gtv_ui_draw_button(g, mem, pal, brc, ct_tr(lib_btns[i].vi, lib_btns[i].en),
                               lib_btns[i].primary, hover_id == lib_btns[i].id, lib_btns[i].enabled, f_btn, dpi);
            gtv_ui_hit_push(hits, brc, lib_btns[i].id, lib_btns[i].enabled);
        }
    }

    if (s_ct.toast.visible) {
        RECT toast_rc = { x, toast_y, x + w, toast_y + toast_h };
        gtv_ui_draw_toast(g, mem, pal, &s_ct.toast, toast_rc, f_sub, dpi);
    }
}

/* ---- Event handlers ---- */
gboolean gtv_charset_pane_handle_hit(HWND parent, int id) {
    if (id < HIT_CT_BASE || id > HIT_CT_MAX) return FALSE;
    CharsetPane *s = &s_ct;

    if (id == HIT_CT_TAB_CONVERT || id == HIT_CT_TAB_LIBRARY) {
        int next = (id == HIT_CT_TAB_LIBRARY) ? CT_TAB_LIBRARY : CT_TAB_CONVERT;
        if (next != s->active_tab) {
            s->active_tab = next;
            if (s->font_dd.open) gtv_ui_dropdown_close(&s->font_dd, parent);
            if (next == CT_TAB_LIBRARY) reload_library_fonts(s);
            InvalidateRect(parent, NULL, FALSE);
        }
        return TRUE;
    }
    if (id >= HIT_CT_SRC_PILL_BASE && id < HIT_CT_SRC_PILL_BASE + 4) {
        s->src_charset = id - HIT_CT_SRC_PILL_BASE;
        g_free(s->src_font_name);
        s->src_font_name = resolve_charset_font(s, s->src_charset);
        update_preview_fonts_and_status(s);
        convert_input_to_output(s, parent, FALSE);
        InvalidateRect(parent, NULL, FALSE);
        return TRUE;
    }
    if (id >= HIT_CT_DST_PILL_BASE && id < HIT_CT_DST_PILL_BASE + 4) {
        s->dst_charset = id - HIT_CT_DST_PILL_BASE;
        g_free(s->dst_font_name);
        s->dst_font_name = resolve_charset_font(s, s->dst_charset);
        update_preview_fonts_and_status(s);
        convert_input_to_output(s, parent, FALSE);
        InvalidateRect(parent, NULL, FALSE);
        return TRUE;
    }
    if (id == HIT_CT_SRC_FONT_PICK || id == HIT_CT_DST_FONT_PICK) {
        int tgt = (id == HIT_CT_DST_FONT_PICK) ? 1 : 0;
        if (s->font_dd.open && s->font_dd_target == tgt) {
            gtv_ui_dropdown_close(&s->font_dd, parent);
        } else {
            s->font_dd_target = tgt;
            gtv_ui_dropdown_open(&s->font_dd);
        }
        InvalidateRect(parent, NULL, FALSE);
        return TRUE;
    }
    if (id == HIT_CT_DD_SEARCH) {
        if (s->font_dd.search_hwnd) SetFocus(s->font_dd.search_hwnd);
        return TRUE;
    }
    if (id == HIT_CT_DD_CLEAR) {
        s->font_dd.query[0] = '\0';
        s->font_dd.list.scroll_pos = 0;
        if (s->font_dd.search_hwnd) {
            SetWindowTextW(s->font_dd.search_hwnd, L"");
            SetFocus(s->font_dd.search_hwnd);
        }
        InvalidateRect(parent, NULL, FALSE);
        return TRUE;
    }
    if (id >= HIT_CT_DD_ITEM_BASE && s->font_names) {
        guint idx = (guint)(id - HIT_CT_DD_ITEM_BASE);
        if (idx < s->font_names->len) {
            const gchar *fn = g_ptr_array_index(s->font_names, idx);
            if (s->font_dd_target == 0) {
                g_free(s->src_font_name);
                s->src_font_name = g_strdup(fn);
                save_charset_font_name(s, s->src_charset, fn, NULL);
            } else {
                g_free(s->dst_font_name);
                s->dst_font_name = g_strdup(fn);
                save_charset_font_name(s, s->dst_charset, fn, NULL);
            }
            gtv_ui_dropdown_close(&s->font_dd, parent);
            update_preview_fonts_and_status(s);
            InvalidateRect(parent, NULL, FALSE);
        }
        return TRUE;
    }
    if (id == HIT_CT_CONVERT) {
        convert_input_to_output(s, parent, TRUE);
        return TRUE;
    }
    if (id == HIT_CT_SWAP) {
        gint tmp_cs = s->src_charset;
        s->src_charset = s->dst_charset;
        s->dst_charset = tmp_cs;
        g_free(s->src_font_name);
        g_free(s->dst_font_name);
        s->src_font_name = resolve_charset_font(s, s->src_charset);
        s->dst_font_name = resolve_charset_font(s, s->dst_charset);
        if (s->input_hwnd && s->output_hwnd) {
            gint il = GetWindowTextLengthW(s->input_hwnd);
            gint ol = GetWindowTextLengthW(s->output_hwnd);
            wchar_t *it = g_new0(wchar_t, (gsize)il + 1);
            wchar_t *ot = g_new0(wchar_t, (gsize)ol + 1);
            GetWindowTextW(s->input_hwnd, it, il + 1);
            GetWindowTextW(s->output_hwnd, ot, ol + 1);
            SetWindowTextW(s->input_hwnd, ot);
            SetWindowTextW(s->output_hwnd, it);
            g_free(it);
            g_free(ot);
        }
        update_preview_fonts_and_status(s);
        InvalidateRect(parent, NULL, FALSE);
        return TRUE;
    }
    if (id == HIT_CT_COPY) {
        gint len = s->output_hwnd ? GetWindowTextLengthW(s->output_hwnd) : 0;
        if (len > 0) {
            HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, ((SIZE_T)len + 1) * sizeof(wchar_t));
            if (mem) {
                wchar_t *data = GlobalLock(mem);
                if (data) {
                    GetWindowTextW(s->output_hwnd, data, len + 1);
                    GlobalUnlock(mem);
                    if (OpenClipboard(parent)) {
                        EmptyClipboard();
                        if (!SetClipboardData(CF_UNICODETEXT, mem)) GlobalFree(mem);
                        else gtv_ui_toast_show(&s->toast, parent, TIMER_CT_TOAST,
                                               ct_tr("Đã sao chép kết quả vào clipboard.", "Copied result to clipboard."),
                                               GTV_UI_TOAST_SUCCESS, 2000);
                        CloseClipboard();
                    } else GlobalFree(mem);
                } else GlobalFree(mem);
            }
        } else {
            gtv_ui_toast_show(&s->toast, parent, TIMER_CT_TOAST,
                              ct_tr("Chưa có kết quả để sao chép.", "No output to copy yet."),
                              GTV_UI_TOAST_WARNING, 2000);
        }
        return TRUE;
    }
    if (id == HIT_CT_CREATE_FONT) {
        create_font_family(parent, s);
        return TRUE;
    }
    if (id >= HIT_CT_LIB_ROW_BASE && id < HIT_CT_DD_ITEM_BASE) {
        s->lib_list.selected = id - HIT_CT_LIB_ROW_BASE;
        InvalidateRect(parent, NULL, FALSE);
        return TRUE;
    }
    if (id == HIT_CT_LIB_OPEN_DIR) {
        if (s->output_font_directory) {
            g_mkdir_with_parents(s->output_font_directory, 0755);
            gunichar2 *wdir = ct_wide(s->output_font_directory);
            if (wdir) {
                ShellExecuteW(parent, L"open", (LPCWSTR)wdir, NULL, NULL, SW_SHOWNORMAL);
                g_free(wdir);
            }
        }
        return TRUE;
    }
    if (id == HIT_CT_LIB_INSTALL) {
        if (s->library_fonts && s->lib_list.selected >= 0 &&
            s->lib_list.selected < (int)s->library_fonts->len) {
            const GtvGeneratedFont *f = g_ptr_array_index(s->library_fonts, (guint)s->lib_list.selected);
            if (f && f->path) {
                gunichar2 *wp = ct_wide(f->path);
                if (wp) {
                    ShellExecuteW(parent, L"open", (LPCWSTR)wp, NULL, NULL, SW_SHOWNORMAL);
                    g_free(wp);
                    gtv_ui_toast_show(&s->toast, parent, TIMER_CT_TOAST,
                                      ct_tr("Đã mở trình cài đặt font của Windows.", "Opened Windows Font Installer."),
                                      GTV_UI_TOAST_INFO, 2500);
                }
            }
        }
        return TRUE;
    }
    if (id == HIT_CT_LIB_DELETE) {
        if (s->library_fonts && s->lib_list.selected >= 0 &&
            s->lib_list.selected < (int)s->library_fonts->len) {
            const GtvGeneratedFont *f = g_ptr_array_index(s->library_fonts, (guint)s->lib_list.selected);
            if (f && f->path) {
                gunichar2 *wp = ct_wide(f->path);
                if (wp) { RemoveFontResourceExW((LPCWSTR)wp, FR_PRIVATE, NULL); g_free(wp); }
                for (guint i = 0; i < s->private_fonts->len; i++) {
                    if (g_strcmp0(g_ptr_array_index(s->private_fonts, i), f->path) == 0) {
                        g_ptr_array_remove_index(s->private_fonts, i);
                        break;
                    }
                }
                if (g_remove(f->path) == 0) {
                    reload_library_fonts(s);
                    if (s->generated_families) {
                        g_hash_table_remove_all(s->generated_families);
                        for (guint i = 0; s->library_fonts && i < s->library_fonts->len; i++) {
                            const GtvGeneratedFont *lf = g_ptr_array_index(s->library_fonts, i);
                            if (lf && lf->family && lf->charset >= GTV_CHARSET_TCVN3 &&
                                lf->charset <= GTV_CHARSET_VIQR) {
                                g_hash_table_replace(s->generated_families,
                                                     g_ascii_strdown(lf->family, -1),
                                                     GINT_TO_POINTER(lf->charset));
                            }
                        }
                    }
                    if (s->missing_glyph_cache)
                        g_hash_table_remove_all(s->missing_glyph_cache);
                    refresh_font_names(s);
                    update_preview_fonts_and_status(s);
                    gtv_ui_toast_show(&s->toast, parent, TIMER_CT_TOAST,
                                      ct_tr("Đã xoá font khỏi thư viện.", "Deleted font from library."),
                                      GTV_UI_TOAST_SUCCESS, 2500);
                } else {
                    gtv_ui_toast_show(&s->toast, parent, TIMER_CT_TOAST,
                                      ct_tr("Không thể xoá file font (đang được sử dụng).", "Could not delete font file (in use)."),
                                      GTV_UI_TOAST_ERROR, 3000);
                }
                InvalidateRect(parent, NULL, FALSE);
            }
        }
        return TRUE;
    }
    if (id == HIT_CT_LIB_REFRESH) {
        reload_library_fonts(s);
        gtv_ui_toast_show(&s->toast, parent, TIMER_CT_TOAST,
                          ct_tr("Đã làm mới thư viện font.", "Refreshed font library."),
                          GTV_UI_TOAST_INFO, 1800);
        InvalidateRect(parent, NULL, FALSE);
        return TRUE;
    }
    return TRUE;
}

gboolean gtv_charset_pane_mousedown(HWND parent, POINT pt) {
    if (!s_ct.initialized) return FALSE;
    if (s_ct.font_dd.open && gtv_ui_list_sb_down(&s_ct.font_dd.list, parent, pt)) {
        InvalidateRect(parent, NULL, FALSE);
        return TRUE;
    }
    if (s_ct.active_tab == CT_TAB_LIBRARY && gtv_ui_list_sb_down(&s_ct.lib_list, parent, pt)) {
        InvalidateRect(parent, NULL, FALSE);
        return TRUE;
    }
    return FALSE;
}

gboolean gtv_charset_pane_mousemove(HWND parent, POINT pt) {
    if (!s_ct.initialized) return FALSE;
    if (gtv_ui_list_sb_move(&s_ct.font_dd.list, pt) || gtv_ui_list_sb_move(&s_ct.lib_list, pt)) {
        InvalidateRect(parent, NULL, FALSE);
        return TRUE;
    }
    return FALSE;
}

gboolean gtv_charset_pane_mouseup(HWND parent, POINT pt, int hit_id) {
    if (!s_ct.initialized) return FALSE;
    if (gtv_ui_list_sb_up(&s_ct.font_dd.list) || gtv_ui_list_sb_up(&s_ct.lib_list))
        return TRUE;
    if (hit_id == 0 && s_ct.font_dd.open && !PtInRect(&s_ct.font_dd.drop_rc, pt)) {
        gtv_ui_dropdown_close(&s_ct.font_dd, parent);
        InvalidateRect(parent, NULL, FALSE);
        return TRUE;
    }
    return FALSE;
}

gboolean gtv_charset_pane_wheel(HWND parent, int delta) {
    if (!s_ct.initialized) return FALSE;
    if (s_ct.font_dd.open) {
        if (gtv_ui_list_wheel(&s_ct.font_dd.list, delta, 40))
            InvalidateRect(parent, NULL, FALSE);
        return TRUE;
    }
    if (s_ct.active_tab == CT_TAB_LIBRARY) {
        if (gtv_ui_list_wheel(&s_ct.lib_list, delta, 40))
            InvalidateRect(parent, NULL, FALSE);
        return TRUE;
    }
    return FALSE;
}

gboolean gtv_charset_pane_keydown(HWND parent, WPARAM vk) {
    if (!s_ct.initialized) return FALSE;
    if (s_ct.font_dd.open) {
        if (vk == VK_ESCAPE) {
            gtv_ui_dropdown_close(&s_ct.font_dd, parent);
            InvalidateRect(parent, NULL, FALSE);
            return TRUE;
        }
        if (gtv_ui_dropdown_keydown(&s_ct.font_dd, vk)) {
            InvalidateRect(parent, NULL, FALSE);
            return TRUE;
        }
    }
    return FALSE;
}

gboolean gtv_charset_pane_command(HWND parent, WPARAM wp) {
    if (!s_ct.initialized) return FALSE;
    if (LOWORD(wp) == IDC_CT_INPUT_EDIT && HIWORD(wp) == EN_CHANGE) {
        convert_input_to_output(&s_ct, parent, FALSE);
        return TRUE;
    }
    if (gtv_ui_dropdown_handle_command(&s_ct.font_dd, wp)) {
        InvalidateRect(parent, NULL, FALSE);
        return TRUE;
    }
    return FALSE;
}

HBRUSH gtv_charset_pane_ctlcolor(HDC hdc, HWND ctl) {
    if (!s_ct.initialized) return NULL;
    HBRUSH dd_br = gtv_ui_dropdown_ctlcolor(&s_ct.font_dd, hdc, ctl);
    if (dd_br) return dd_br;
    if (ctl == s_ct.input_hwnd || ctl == s_ct.output_hwnd) {
        const GtvUiPalette *pal = gtv_ui_palette();
        SetTextColor(hdc, pal->text_primary);
        SetBkColor(hdc, pal->surface_rgb);
        if (!s_ct.edit_brush || s_ct.edit_brush_col != pal->surface_rgb) {
            if (s_ct.edit_brush) DeleteObject(s_ct.edit_brush);
            s_ct.edit_brush = CreateSolidBrush(pal->surface_rgb);
            s_ct.edit_brush_col = pal->surface_rgb;
        }
        return s_ct.edit_brush;
    }
    return NULL;
}

gboolean gtv_charset_pane_timer(HWND parent, WPARAM timer_id) {
    if (timer_id == TIMER_CT_TOAST) {
        gtv_ui_toast_tick(&s_ct.toast, parent, TIMER_CT_TOAST);
        return TRUE;
    }
    return FALSE;
}

void WINAPI gtv_charset_tool_show(HWND owner) {
    gtv_setup_show_charset(owner);
}
