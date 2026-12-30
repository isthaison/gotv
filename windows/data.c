#include "data.h"
#include "app.h"
#include "gif_download.h"
#include "resource.h"
#include "setup.h"
#include "win_utf.h"
#include "win_ui.h"
#include "internal.h"
#define COBJMACROS
#include <windows.h>
#include <commdlg.h>
#include <d2d1.h>
#include <dwrite.h>
#include <shellapi.h>
#include <glib.h>

typedef struct GpImage GpImage;
GpStatus WINAPI GdipLoadImageFromFile(const WCHAR *filename, GpImage **image);
GpStatus WINAPI GdipDisposeImage(GpImage *image);
GpStatus WINAPI GdipDrawImageRectI(GpGraphics *graphics, GpImage *image, INT x, INT y, INT width, INT height);

enum {
    DATA_TAB_MACRO = 0,
    DATA_TAB_EMOJI = 1,
    DATA_TAB_GIF   = 2
};

enum {
    HIT_DATA_NONE = 0,
    HIT_DATA_MACRO = 10,
    HIT_DATA_EMOJI = 11,
    HIT_DATA_SAVE = 12,
    HIT_DATA_DELETE = 13,
    HIT_DATA_FOLDER = 14,
    HIT_DATA_CLOSE = 15,
    HIT_DATA_SCROLLBAR = 16,
    HIT_DATA_GIF = 17,
    HIT_DATA_PICK_GIF = 18,
    HIT_DATA_DL_GIF = 19,
    HIT_DATA_ROW_BASE = 1000
};

#define IDC_EDIT_KEY    501
#define IDC_EDIT_VALUE  502
#define TIMER_DATA_TOAST 4301
#define WM_GTV_GIF_PACK_DONE (WM_APP + 41)

static HWND s_hwndData = NULL;
static BOOL s_dataEmbedded = FALSE;
static HWND s_hwndKey = NULL;
static HWND s_hwndVal = NULL;
static HFONT s_hEditFont = NULL;
static HBRUSH s_hEditBrush = NULL;
static int s_dataTab = DATA_TAB_MACRO;
static GHashTable *s_gifThumbs = NULL; /* resolved utf8 path -> GpImage* */
static int s_hoverId = HIT_DATA_NONE;
static RECT s_listRect = {0};
static GtvUiScrollList s_list;
static GtvUiToast s_toast;
static GtvUiHit s_hits[64];
static GtvUiHitList s_hitList;

static HMODULE s_hD2D1 = NULL;
static HMODULE s_hDWrite = NULL;
static ID2D1Factory *s_d2dFactory = NULL;
static IDWriteFactory *s_dwFactory = NULL;
static ID2D1DCRenderTarget *s_d2dRT = NULL;
static ID2D1SolidColorBrush *s_d2dBrush = NULL;
static IDWriteTextFormat *s_dwEmojiFmt = NULL;
static UINT s_dwFmtDpi = 0;

static void release_d2d(void) {
    if (s_dwEmojiFmt) { IDWriteTextFormat_Release(s_dwEmojiFmt); s_dwEmojiFmt = NULL; }
    if (s_d2dBrush) { ID2D1SolidColorBrush_Release(s_d2dBrush); s_d2dBrush = NULL; }
    if (s_d2dRT) { ID2D1DCRenderTarget_Release(s_d2dRT); s_d2dRT = NULL; }
    if (s_dwFactory) { IDWriteFactory_Release(s_dwFactory); s_dwFactory = NULL; }
    if (s_d2dFactory) { ID2D1Factory_Release(s_d2dFactory); s_d2dFactory = NULL; }
    s_dwFmtDpi = 0;
}

static void dispose_gp_image_cb(gpointer p) {
    if (p) GdipDisposeImage((GpImage *)p);
}

static void clear_gif_thumbs(void) {
    if (s_gifThumbs) {
        g_hash_table_destroy(s_gifThumbs);
        s_gifThumbs = NULL;
    }
}

static GpImage *get_gif_thumb(const gchar *val) {
    gchar *resolved = gtv_gif_resolve_path(val);
    if (!resolved) return NULL;
    if (!s_gifThumbs)
        s_gifThumbs = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, dispose_gp_image_cb);
    gpointer cached = NULL;
    if (g_hash_table_lookup_extended(s_gifThumbs, resolved, NULL, &cached)) {
        g_free(resolved);
        return (GpImage *)cached;
    }
    gunichar2 *w = g_utf8_to_utf16(resolved, -1, NULL, NULL, NULL);
    GpImage *img = NULL;
    if (w) {
        if (GdipLoadImageFromFile((const WCHAR *)w, &img) != 0) img = NULL;
        g_free(w);
    }
    g_hash_table_insert(s_gifThumbs, resolved, img);
    return img;
}

static guint data_tab_count(void) {
    if (s_dataTab == DATA_TAB_GIF) return gtv_gif_count();
    return gtv_table_count(s_dataTab == DATA_TAB_EMOJI);
}

static gboolean data_tab_get(guint idx, const gchar **k, const gchar **v) {
    if (s_dataTab == DATA_TAB_GIF) return gtv_gif_get(idx, k, v);
    return gtv_table_get(s_dataTab == DATA_TAB_EMOJI, idx, k, v);
}

static const GUID GTV_IID_IDWriteFactory = {
    0xb859ee5a, 0xd838, 0x4b5b, { 0xa2, 0xe8, 0x1a, 0xdc, 0x7d, 0x93, 0xdb, 0x48 }
};

static gboolean ensure_d2d(UINT dpi, COLORREF text_col) {
    typedef HRESULT (WINAPI *PfnD2D1CreateFactory)(D2D1_FACTORY_TYPE, REFIID, const D2D1_FACTORY_OPTIONS *, void **);
    typedef HRESULT (WINAPI *PfnDWriteCreateFactory)(DWRITE_FACTORY_TYPE, REFIID, IUnknown **);
    if (!s_hD2D1) s_hD2D1 = LoadLibraryW(L"d2d1.dll");
    if (!s_hDWrite) s_hDWrite = LoadLibraryW(L"dwrite.dll");
    if (!s_hD2D1 || !s_hDWrite) return FALSE;

    if (!s_d2dFactory) {
        PfnD2D1CreateFactory pfn = (PfnD2D1CreateFactory)(void *)GetProcAddress(s_hD2D1, "D2D1CreateFactory");
        if (!pfn || FAILED(pfn(D2D1_FACTORY_TYPE_SINGLE_THREADED, &IID_ID2D1Factory, NULL, (void **)&s_d2dFactory)))
            return FALSE;
    }
    if (!s_dwFactory) {
        PfnDWriteCreateFactory pfn = (PfnDWriteCreateFactory)(void *)GetProcAddress(s_hDWrite, "DWriteCreateFactory");
        if (!pfn || FAILED(pfn(DWRITE_FACTORY_TYPE_SHARED, &GTV_IID_IDWriteFactory, (IUnknown **)&s_dwFactory)))
            return FALSE;
    }
    if (!s_d2dRT) {
        D2D1_RENDER_TARGET_PROPERTIES props = {
            D2D1_RENDER_TARGET_TYPE_DEFAULT,
            { DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE },
            96.0f, 96.0f, D2D1_RENDER_TARGET_USAGE_NONE, D2D1_FEATURE_LEVEL_DEFAULT
        };
        if (FAILED(ID2D1Factory_CreateDCRenderTarget(s_d2dFactory, &props, &s_d2dRT)))
            return FALSE;
    }
    if (!s_d2dBrush) {
        D2D1_COLOR_F col = { GetRValue(text_col) / 255.0f, GetGValue(text_col) / 255.0f, GetBValue(text_col) / 255.0f, 1.0f };
        if (FAILED(ID2D1DCRenderTarget_CreateSolidColorBrush(s_d2dRT, &col, NULL, &s_d2dBrush)))
            return FALSE;
    } else {
        D2D1_COLOR_F col = { GetRValue(text_col) / 255.0f, GetGValue(text_col) / 255.0f, GetBValue(text_col) / 255.0f, 1.0f };
        ID2D1SolidColorBrush_SetColor(s_d2dBrush, &col);
    }
    if (!s_dwEmojiFmt || s_dwFmtDpi != dpi) {
        if (s_dwEmojiFmt) { IDWriteTextFormat_Release(s_dwEmojiFmt); s_dwEmojiFmt = NULL; }
        FLOAT fsz = (FLOAT)MulDiv(15, (int)dpi, 96);
        if (FAILED(IDWriteFactory_CreateTextFormat(s_dwFactory, L"Segoe UI Emoji", NULL,
                DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                fsz, L"en-US", &s_dwEmojiFmt)))
            return FALSE;
        IDWriteTextFormat_SetParagraphAlignment(s_dwEmojiFmt, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        IDWriteTextFormat_SetWordWrapping(s_dwEmojiFmt, DWRITE_WORD_WRAPPING_NO_WRAP);
        s_dwFmtDpi = dpi;
    }
    return TRUE;
}

static inline int dsc(int px, UINT dpi) { return gtv_ui_scale(px, dpi); }

static void d_button(GpGraphics *g, HDC hdc, const GtvUiPalette *pal, RECT rc, const char *label,
                     int id, gboolean primary, gboolean enabled, HFONT font, UINT dpi) {
    gtv_ui_draw_button(g, hdc, pal, rc, label, primary, s_hoverId == id, enabled, font, dpi);
    gtv_ui_hit_push(&s_hitList, rc, id, enabled);
}

static void set_edit_text(HWND edit, const char *utf8) {
    if (!edit) return;
    gunichar2 *w = g_utf8_to_utf16(utf8 ? utf8 : "", -1, NULL, NULL, NULL);
    SetWindowTextW(edit, w ? (LPCWSTR)w : L"");
    g_free(w);
}

static gchar *get_edit_text(HWND edit, int max_chars) {
    if (!edit) return g_strdup("");
    wchar_t *buf = g_new0(wchar_t, (gsize)max_chars + 1);
    GetWindowTextW(edit, buf, max_chars);
    gchar *u8 = g_utf16_to_utf8((const gunichar2 *)buf, -1, NULL, NULL, NULL);
    g_free(buf);
    return u8 ? u8 : g_strdup("");
}

static void warn_msg(HWND hwnd, const gchar *utf8) {
    gunichar2 *w = g_utf8_to_utf16(utf8, -1, NULL, NULL, NULL);
    MessageBoxW(hwnd, w ? (LPCWSTR)w : L"", L"GoTV", MB_OK | MB_ICONWARNING);
    g_free(w);
}

static void persist_or_warn(HWND hwnd) {
    GError *err = NULL;
    gboolean ok = (s_dataTab == DATA_TAB_GIF)
        ? gtv_gif_save(&err)
        : gtv_table_save(s_dataTab == DATA_TAB_EMOJI, &err);
    if (!ok) {
        warn_msg(hwnd, err ? err->message : gtv_i18n("Không lưu được file dữ liệu.", "Could not save data file."));
        g_clear_error(&err);
        return;
    }
    clear_gif_thumbs();
    gtv_tables_reload();
}

static void on_save(HWND hwnd) {
    gchar *key = get_edit_text(s_hwndKey, 256);
    gchar *val = get_edit_text(s_hwndVal, 1024);
    g_strstrip(key);
    g_strstrip(val);
    gboolean ok = (s_dataTab == DATA_TAB_GIF)
        ? gtv_gif_set(key, val)
        : gtv_table_set(s_dataTab == DATA_TAB_EMOJI, key, val);
    if (!ok) {
        gtv_ui_toast_show(&s_toast, hwnd, TIMER_DATA_TOAST,
                          gtv_i18n("Khóa/giá trị không hợp lệ (khóa không chứa dấu cách hay dấu =).",
                                   "Invalid key/value (key cannot contain spaces or '=')."),
                          GTV_UI_TOAST_WARNING, 2800);
    } else {
        persist_or_warn(hwnd);
        gtv_ui_toast_show(&s_toast, hwnd, TIMER_DATA_TOAST,
                          gtv_i18n("Đã lưu thay đổi.", "Saved entry."),
                          GTV_UI_TOAST_SUCCESS, 2000);
        InvalidateRect(hwnd, NULL, FALSE);
    }
    g_free(key);
    g_free(val);
}

static void on_delete(HWND hwnd) {
    if (s_list.selected < 0) return;
    const gchar *k = NULL;
    if (!data_tab_get((guint)s_list.selected, &k, NULL) || !k) return;
    gchar *k_copy = g_strdup(k);
    gboolean removed = (s_dataTab == DATA_TAB_GIF)
        ? gtv_gif_remove(k_copy)
        : gtv_table_remove(s_dataTab == DATA_TAB_EMOJI, k_copy);
    g_free(k_copy);
    if (removed) {
        persist_or_warn(hwnd);
        s_list.selected = -1;
        set_edit_text(s_hwndKey, "");
        set_edit_text(s_hwndVal, "");
        gtv_ui_toast_show(&s_toast, hwnd, TIMER_DATA_TOAST,
                          gtv_i18n("Đã xóa mục đã chọn.", "Deleted selected entry."),
                          GTV_UI_TOAST_INFO, 2000);
        InvalidateRect(hwnd, NULL, FALSE);
    }
}

static gboolean import_one_gif_file(const gchar *src_u8, gboolean use_current_key,
                                    gchar **out_last_key, gchar **out_last_base) {
    if (!src_u8 || !*src_u8) return FALSE;
    gchar *lower = g_ascii_strdown(src_u8, -1);
    gboolean is_gif = g_str_has_suffix(lower, ".gif");
    g_free(lower);
    if (!is_gif) return FALSE;

    gchar *base = g_path_get_basename(src_u8);
    gchar *gif_dir = gtv_gif_dir();
    g_mkdir_with_parents(gif_dir, 0755);
    gchar *dst_u8 = g_build_filename(gif_dir, base, NULL);

    gchar *bytes = NULL;
    gsize len = 0;
    if (g_strcmp0(src_u8, dst_u8) != 0 && g_file_get_contents(src_u8, &bytes, &len, NULL)) {
        g_file_set_contents(dst_u8, bytes, (gssize)len, NULL);
        g_free(bytes);
    }

    gchar *key = NULL;
    if (use_current_key) {
        gchar *cur_key = get_edit_text(s_hwndKey, 256);
        g_strstrip(cur_key);
        if (*cur_key) key = cur_key;
        else g_free(cur_key);
    }
    if (!key) {
        gsize blen = strlen(base);
        gchar *stem = (blen > 4) ? g_strndup(base, blen - 4) : g_strdup(base);
        for (gchar *c = stem; *c; c++) {
            if (g_ascii_isspace((guchar)*c) || *c == '=') *c = '_';
        }
        key = g_strdup_printf("::%s", stem);
        g_free(stem);
    }

    gboolean ok = gtv_gif_set(key, base);
    if (ok) {
        if (out_last_key) { g_free(*out_last_key); *out_last_key = g_strdup(key); }
        if (out_last_base) { g_free(*out_last_base); *out_last_base = g_strdup(base); }
    }
    g_free(key);
    g_free(dst_u8);
    g_free(gif_dir);
    g_free(base);
    return ok;
}

static void finish_gif_import(HWND hwnd, guint added, const gchar *last_key, const gchar *last_base) {
    if (added == 0) return;
    GError *err = NULL;
    if (!gtv_gif_save(&err)) {
        gtv_ui_toast_show(&s_toast, hwnd, TIMER_DATA_TOAST,
                          err ? err->message : gtv_i18n("Không lưu được bảng GIF.", "Failed to save GIF table."),
                          GTV_UI_TOAST_ERROR, 3000);
        g_clear_error(&err);
        return;
    }
    clear_gif_thumbs();
    if (last_key) set_edit_text(s_hwndKey, last_key);
    if (last_base) set_edit_text(s_hwndVal, last_base);
    gchar *msg = g_strdup_printf(gtv_i18n("Đã thêm %u ảnh GIF.", "Added %u GIF(s)."), added);
    gtv_ui_toast_show(&s_toast, hwnd, TIMER_DATA_TOAST, msg, GTV_UI_TOAST_SUCCESS, 2400);
    g_free(msg);
    InvalidateRect(hwnd, NULL, FALSE);
}

static void on_pick_gif(HWND hwnd) {
    WCHAR *file_buf = g_new0(WCHAR, 8192);
    OPENFILENAMEW ofn;
    memset(&ofn, 0, sizeof(ofn));
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = hwnd;
    ofn.lpstrFilter = L"Animated GIF (*.gif)\0*.gif\0All Files (*.*)\0*.*\0";
    ofn.lpstrFile = file_buf;
    ofn.nMaxFile = 8192;
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR
              | OFN_ALLOWMULTISELECT | OFN_EXPLORER;
    if (!GetOpenFileNameW(&ofn)) {
        g_free(file_buf);
        return;
    }

    guint added = 0;
    gchar *last_key = NULL, *last_base = NULL;
    WCHAR *p = file_buf;
    size_t first_len = wcslen(p);
    if (p[first_len + 1] == L'\0') {
        /* Single file selected */
        gchar *src_u8 = g_utf16_to_utf8((const gunichar2 *)p, -1, NULL, NULL, NULL);
        if (import_one_gif_file(src_u8, TRUE, &last_key, &last_base)) added++;
        g_free(src_u8);
    } else {
        /* Multiple files selected: first string is directory, followed by filenames */
        gchar *dir_u8 = g_utf16_to_utf8((const gunichar2 *)p, -1, NULL, NULL, NULL);
        p += first_len + 1;
        while (*p) {
            gchar *name_u8 = g_utf16_to_utf8((const gunichar2 *)p, -1, NULL, NULL, NULL);
            if (dir_u8 && name_u8) {
                gchar *full_u8 = g_build_filename(dir_u8, name_u8, NULL);
                if (import_one_gif_file(full_u8, FALSE, &last_key, &last_base)) added++;
                g_free(full_u8);
            }
            g_free(name_u8);
            p += wcslen(p) + 1;
        }
        g_free(dir_u8);
    }
    g_free(file_buf);
    finish_gif_import(hwnd, added, last_key, last_base);
    g_free(last_key);
    g_free(last_base);
}

static void layout_edits(HWND hwnd, int cw, int ch);

static void on_drop_gif_files(HWND hwnd, HDROP hDrop) {
    UINT count = DragQueryFileW(hDrop, 0xFFFFFFFF, NULL, 0);
    guint added = 0;
    gchar *last_key = NULL, *last_base = NULL;
    for (UINT i = 0; i < count; i++) {
        WCHAR path[MAX_PATH] = {0};
        if (DragQueryFileW(hDrop, i, path, MAX_PATH) > 0) {
            gchar *src_u8 = g_utf16_to_utf8((const gunichar2 *)path, -1, NULL, NULL, NULL);
            if (import_one_gif_file(src_u8, FALSE, &last_key, &last_base)) added++;
            g_free(src_u8);
        }
    }
    DragFinish(hDrop);
    if (added > 0) {
        if (s_dataTab != DATA_TAB_GIF) {
            s_dataTab = DATA_TAB_GIF;
            gtv_ui_list_reset(&s_list);
            RECT cr;
            GetClientRect(hwnd, &cr);
            layout_edits(hwnd, cr.right, cr.bottom);
        }
        finish_gif_import(hwnd, added, last_key, last_base);
    } else {
        gtv_ui_toast_show(&s_toast, hwnd, TIMER_DATA_TOAST,
                          gtv_i18n("Chỉ hỗ trợ kéo thả file .gif.", "Only .gif files are supported."),
                          GTV_UI_TOAST_INFO, 2200);
        InvalidateRect(hwnd, NULL, FALSE);
    }
    g_free(last_key);
    g_free(last_base);
}

static void on_folder(void) {
    gchar *dir = (s_dataTab == DATA_TAB_GIF)
        ? gtv_gif_dir()
        : gtv_user_path(g_get_user_config_dir(), NULL);
    if (dir && s_dataTab == DATA_TAB_GIF)
        g_mkdir_with_parents(dir, 0755);
    gunichar2 *w = g_utf8_to_utf16(dir ? dir : "", -1, NULL, NULL, NULL);
    if (w) {
        ShellExecuteW(NULL, L"open", (LPCWSTR)w, NULL, NULL, SW_SHOWNORMAL);
        g_free(w);
    }
    g_free(dir);
}

static void layout_edits(HWND hwnd, int cw, int ch) {
    UINT dpi = gtv_ui_dpi(hwnd);
    int pad = dsc(16, dpi);
    int lbl_w = dsc(84, dpi);
    int ed_h = dsc(24, dpi);
    int row2_y = ch - dsc(110, dpi);
    int row1_y = row2_y - dsc(32, dpi);
    int ed_x = pad + lbl_w;
    int preview_reserve = (s_dataTab == DATA_TAB_GIF) ? dsc(72, dpi) : 0;
    int ed_w = cw - pad - ed_x - preview_reserve;
    if (ed_w < dsc(120, dpi)) ed_w = dsc(120, dpi);
    if (s_hwndKey) MoveWindow(s_hwndKey, ed_x, row1_y, ed_w, ed_h, TRUE);
    if (s_hwndVal) MoveWindow(s_hwndVal, ed_x, row2_y, ed_w, ed_h, TRUE);
}

static void paint_data_window(HWND hwnd, HDC out_hdc, int cw, int ch) {
    UINT dpi = gtv_ui_dpi(hwnd);
    GtvUiCanvas cv;
    if (!gtv_ui_canvas_begin(&cv, out_hdc, cw, ch)) return;
    HDC mem = cv.mem_dc;
    GpGraphics *g = cv.g;

    const GtvUiPalette *pal = gtv_ui_palette();
    HFONT f_hdr = gtv_ui_make_font(14, FW_SEMIBOLD, dpi);
    HFONT f_txt = gtv_ui_make_font(12, FW_NORMAL, dpi);
    HFONT f_sub = gtv_ui_make_font(11, FW_NORMAL, dpi);
    HFONT f_btn = gtv_ui_make_font(12, FW_MEDIUM, dpi);
    gtv_ui_hit_reset(&s_hitList);

    gtv_ui_fill_round_rect(g, 0, 0, (REAL)cw, (REAL)ch, 0, pal->bg, 0);

    int pad = dsc(16, dpi);
    int y = pad;

    /* Underline tabs: Macro | Emoji | GIF */
    int tab_w = dsc(360, dpi), tab_h = dsc(34, dpi);
    const GtvUiTabItem data_tabs[3] = {
        { .label = gtv_i18n("Macro (gõ tắt)", "Macro (shortcuts)"), .id = HIT_DATA_MACRO },
        { .label = "Emoji",                                         .id = HIT_DATA_EMOJI },
        { .label = "GIF (Dev)",                                     .id = HIT_DATA_GIF   },
    };
    RECT tabs_rc = { pad, y, pad + tab_w, y + tab_h };
    gtv_ui_draw_tabs(g, mem, pal, &s_hitList, tabs_rc, data_tabs, 3,
                     s_dataTab, s_hoverId, GTV_UI_TABS_UNDERLINE, f_btn, dpi);
    y += tab_h + dsc(12, dpi);

    /* List card */
    int bottom_reserve = dsc(154, dpi);
    int list_h = ch - y - bottom_reserve;
    if (list_h < dsc(120, dpi)) list_h = dsc(120, dpi);
    s_listRect = (RECT){ pad, y, cw - pad, y + list_h };
    gtv_ui_draw_card(g, pal, pad, y, cw - pad * 2, list_h, dpi);

    int col_w = (cw - pad * 2) / 3;
    int hdr_h = dsc(28, dpi);
    RECT h_k = { pad + dsc(12, dpi), y + dsc(4, dpi), pad + col_w, y + hdr_h };
    RECT h_v = { pad + col_w + dsc(8, dpi), y + dsc(4, dpi), cw - pad - dsc(12, dpi), y + hdr_h };
    gtv_ui_draw_text_u8(mem, gtv_i18n("Từ gõ", "Shortcut"), &h_k, pal->text_secondary, f_hdr, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    gtv_ui_draw_text_u8(mem,
                        (s_dataTab == DATA_TAB_GIF) ? gtv_i18n("Ảnh GIF", "GIF file")
                                                    : gtv_i18n("Nội dung", "Expansion"),
                        &h_v, pal->text_secondary, f_hdr, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

    int row_h = dsc(s_dataTab == DATA_TAB_GIF ? 36 : 26, dpi);
    int ry = y + hdr_h + dsc(4, dpi);
    int body_h = (y + list_h - dsc(8, dpi)) - ry;
    s_list.visible_rows = body_h > 0 ? (body_h / row_h) : 1;
    s_list.total = (int)data_tab_count();
    gtv_ui_list_clamp(&s_list);

    RECT sb_area = { pad, ry, cw - pad - dsc(4, dpi), ry + s_list.visible_rows * row_h };
    int sb_res = gtv_ui_list_draw_scrollbar(g, pal, &s_list, &s_hitList,
                                            HIT_DATA_SCROLLBAR, s_hoverId, sb_area, dpi);

    gboolean use_color_emoji = (s_dataTab == DATA_TAB_EMOJI) && ensure_d2d(dpi, pal->text_primary);

    /* Pass 1: draw all row backgrounds, left-column keys, GIF thumbs, and non-emoji values via GDI/GDI+ */
    int thumb_sz = dsc(28, dpi);
    for (int r = 0; r < s_list.visible_rows && (s_list.scroll_pos + r) < s_list.total; r++) {
        guint idx = (guint)(s_list.scroll_pos + r);
        const gchar *k = NULL, *v = NULL;
        if (!data_tab_get(idx, &k, &v)) continue;
        int row_y = ry + r * row_h;
        RECT rr = { pad + dsc(6, dpi), row_y, cw - pad - dsc(6, dpi) - sb_res, row_y + row_h };
        int hid = HIT_DATA_ROW_BASE + (int)idx;
        gtv_ui_list_draw_row_bg(g, pal, rr, (int)idx == s_list.selected, s_hoverId == hid, dpi);
        RECT rk = { rr.left + dsc(8, dpi), row_y, pad + col_w, row_y + row_h };
        RECT rv = { pad + col_w + dsc(8, dpi), row_y, rr.right - dsc(8, dpi), row_y + row_h };
        gtv_ui_draw_text_u8(mem, k ? k : "", &rk, pal->text_primary, f_txt, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
        if (s_dataTab == DATA_TAB_GIF) {
            int tx = rv.left;
            int ty = row_y + (row_h - thumb_sz) / 2;
            gtv_ui_fill_round_rect(g, (REAL)tx, (REAL)ty, (REAL)thumb_sz, (REAL)thumb_sz,
                                   (REAL)dsc(4, dpi), pal->bg, pal->card_border);
            GpImage *img = get_gif_thumb(v);
            if (img) GdipDrawImageRectI(g, img, tx + 1, ty + 1, thumb_sz - 2, thumb_sz - 2);
            rv.left += thumb_sz + dsc(8, dpi);
            gtv_ui_draw_text_u8(mem, v ? v : "", &rv, pal->text_secondary, f_txt, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
        } else if (!use_color_emoji) {
            gtv_ui_draw_text_u8(mem, v ? v : "", &rv, pal->text_secondary, f_txt, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
        }
        gtv_ui_hit_push(&s_hitList, rr, hid, TRUE);
    }

    /* Pass 2: draw color emojis via Direct2D/DirectWrite without mixing GDI calls inside BeginDraw/EndDraw */
    if (use_color_emoji) {
        RECT full = { 0, 0, cw, ch };
        if (SUCCEEDED(ID2D1DCRenderTarget_BindDC(s_d2dRT, mem, &full))) {
            ID2D1DCRenderTarget_BeginDraw(s_d2dRT);
            for (int r = 0; r < s_list.visible_rows && (s_list.scroll_pos + r) < s_list.total; r++) {
                guint idx = (guint)(s_list.scroll_pos + r);
                const gchar *k = NULL, *v = NULL;
                if (!data_tab_get(idx, &k, &v) || !v || !*v) continue;
                int row_y = ry + r * row_h;
                RECT rr = { pad + dsc(6, dpi), row_y, cw - pad - dsc(6, dpi) - sb_res, row_y + row_h };
                RECT rv = { pad + col_w + dsc(8, dpi), row_y, rr.right - dsc(8, dpi), row_y + row_h };
                glong wlen = 0;
                gunichar2 *wv = g_utf8_to_utf16(v, -1, NULL, &wlen, NULL);
                if (wv) {
                    D2D1_RECT_F dr = { (FLOAT)rv.left, (FLOAT)rv.top, (FLOAT)rv.right, (FLOAT)rv.bottom };
                    ID2D1DCRenderTarget_DrawText(s_d2dRT, (const WCHAR *)wv, (UINT32)wlen,
                        s_dwEmojiFmt, &dr, (ID2D1Brush *)s_d2dBrush,
                        D2D1_DRAW_TEXT_OPTIONS_ENABLE_COLOR_FONT | D2D1_DRAW_TEXT_OPTIONS_CLIP,
                        DWRITE_MEASURING_MODE_NATURAL);
                    g_free(wv);
                }
            }
            ID2D1DCRenderTarget_EndDraw(s_d2dRT, NULL, NULL);
        }
    }

    /* Labels for edits */
    int lbl_w = dsc(80, dpi);
    int row2_y = ch - dsc(110, dpi);
    int row1_y = row2_y - dsc(32, dpi);
    RECT lk = { pad, row1_y, pad + lbl_w, row1_y + dsc(24, dpi) };
    RECT lv = { pad, row2_y, pad + lbl_w, row2_y + dsc(24, dpi) };
    gtv_ui_draw_text_u8(mem, gtv_i18n("Từ gõ:", "Shortcut:"), &lk, pal->text_primary, f_txt, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    gtv_ui_draw_text_u8(mem,
                        (s_dataTab == DATA_TAB_GIF) ? gtv_i18n("File GIF:", "GIF file:")
                                                    : gtv_i18n("Nội dung:", "Expansion:"),
                        &lv, pal->text_primary, f_txt, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

    /* Larger preview box on GIF tab next to edit fields */
    if (s_dataTab == DATA_TAB_GIF) {
        int pv_sz = dsc(58, dpi);
        int pv_x = cw - pad - pv_sz;
        int pv_y = row1_y;
        gtv_ui_fill_round_rect(g, (REAL)pv_x, (REAL)pv_y, (REAL)pv_sz, (REAL)pv_sz,
                               (REAL)dsc(6, dpi), pal->card, pal->card_border);
        gchar *cur_val = get_edit_text(s_hwndVal, 1024);
        g_strstrip(cur_val);
        GpImage *pv_img = (*cur_val) ? get_gif_thumb(cur_val) : NULL;
        if (pv_img) {
            GdipDrawImageRectI(g, pv_img, pv_x + 3, pv_y + 3, pv_sz - 6, pv_sz - 6);
        } else {
            RECT pr = { pv_x, pv_y, pv_x + pv_sz, pv_y + pv_sz };
            gtv_ui_draw_text_u8(mem, "GIF", &pr, pal->text_muted, f_sub, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        }
        g_free(cur_val);
    }

    /* Action buttons */
    int btn_y = ch - dsc(74, dpi);
    int btn_h = dsc(30, dpi);
    int bw1 = dsc(64, dpi), bw2 = dsc(62, dpi), bw3 = dsc(104, dpi), bw4 = dsc(66, dpi);
    int bw_pick = dsc(92, dpi);
    int gap = dsc(6, dpi);
    int bx = pad;
    d_button(g, mem, pal, (RECT){ bx, btn_y, bx + bw1, btn_y + btn_h }, gtv_i18n("Lưu", "Save"), HIT_DATA_SAVE, TRUE, TRUE, f_btn, dpi);
    bx += bw1 + gap;
    if (s_dataTab == DATA_TAB_GIF) {
        int bw_dl = dsc(98, dpi);
        d_button(g, mem, pal, (RECT){ bx, btn_y, bx + bw_pick, btn_y + btn_h },
                 gtv_i18n("Thêm GIF...", "Add GIFs..."), HIT_DATA_PICK_GIF, FALSE, TRUE, f_btn, dpi);
        bx += bw_pick + gap;
        gboolean busy = gtv_gif_pack_downloading();
        d_button(g, mem, pal, (RECT){ bx, btn_y, bx + bw_dl, btn_y + btn_h },
                 busy ? gtv_i18n("Đang tải...", "Loading...")
                      : gtv_i18n("Tải GIF Dev", "Dev GIFs"),
                 HIT_DATA_DL_GIF, FALSE, !busy, f_btn, dpi);
        bx += bw_dl + gap;
        d_button(g, mem, pal, (RECT){ bx, btn_y, bx + bw3, btn_y + btn_h }, gtv_i18n("Mở thư mục", "Open folder"), HIT_DATA_FOLDER, FALSE, TRUE, f_btn, dpi);
        bx += bw3 + gap;
        d_button(g, mem, pal, (RECT){ bx, btn_y, bx + bw2, btn_y + btn_h }, gtv_i18n("Xóa", "Delete"), HIT_DATA_DELETE, FALSE, s_list.selected >= 0, f_btn, dpi);
    } else {
        d_button(g, mem, pal, (RECT){ bx, btn_y, bx + bw2, btn_y + btn_h }, gtv_i18n("Xóa", "Delete"), HIT_DATA_DELETE, FALSE, s_list.selected >= 0, f_btn, dpi);
        bx += bw2 + gap;
        d_button(g, mem, pal, (RECT){ bx, btn_y, bx + bw3, btn_y + btn_h }, gtv_i18n("Mở thư mục", "Open folder"), HIT_DATA_FOLDER, FALSE, TRUE, f_btn, dpi);
    }
    if (!s_dataEmbedded)
        d_button(g, mem, pal, (RECT){ cw - pad - bw4, btn_y, cw - pad, btn_y + btn_h }, gtv_i18n("Đóng", "Close"), HIT_DATA_CLOSE, FALSE, TRUE, f_btn, dpi);

    RECT note_rc = { pad, ch - dsc(36, dpi), cw - pad, ch - dsc(8, dpi) };
    if (s_toast.visible) {
        gtv_ui_draw_toast(g, mem, pal, &s_toast, note_rc, f_sub, dpi);
    } else if (s_dataTab == DATA_TAB_GIF) {
        gtv_ui_draw_text_u8(mem,
                            (data_tab_count() == 0)
                                ? gtv_i18n("Kéo thả file .gif vào đây, bấm \"Thêm GIF...\" (chọn nhiều file), hoặc \"Tải GIF Dev\".",
                                           "Drag & drop .gif files here, click \"Add GIFs...\" (multi-select), or \"Dev GIFs\".")
                                : gtv_i18n("Kéo thả thêm .gif vào đây hoặc gõ ::tên (vd ::lgtm) + Tab → Ctrl+V để dán.",
                                           "Drag & drop more .gif files here or type ::name (e.g. ::lgtm) + Tab → Ctrl+V."),
                            &note_rc, pal->text_muted, f_sub, DT_LEFT | DT_WORDBREAK);
    } else {
        gtv_ui_draw_text_u8(mem, gtv_i18n("Thay đổi lưu vào file riêng của bạn. App đang mở phải khởi động lại mới nhận bảng mới.",
                                          "Changes are saved to your personal file. Open apps must be restarted to reload the new table."),
                            &note_rc, pal->text_muted, f_sub, DT_LEFT | DT_WORDBREAK);
    }

    DeleteObject(f_hdr);
    DeleteObject(f_txt);
    DeleteObject(f_sub);
    DeleteObject(f_btn);
    gtv_ui_canvas_end(&cv);
}

static int d_find_hit(POINT pt) {
    return gtv_ui_hit_find(&s_hitList, pt, HIT_DATA_NONE);
}

static void data_apply_theme(HWND hwnd) {
    const GtvUiPalette *pal = gtv_ui_palette();
    if (!s_dataEmbedded)
        gtv_ui_apply_dwm_frame(hwnd, FALSE);
    if (s_hEditBrush) DeleteObject(s_hEditBrush);
    s_hEditBrush = CreateSolidBrush(pal->edit_bg);
    if (s_hwndKey) InvalidateRect(s_hwndKey, NULL, TRUE);
    if (s_hwndVal) InvalidateRect(s_hwndVal, NULL, TRUE);
    InvalidateRect(hwnd, NULL, TRUE);
}

static LRESULT CALLBACK DataWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
        case WM_CREATE: {
            gtv_ui_gdip_acquire();
            gtv_ui_hit_init(&s_hitList, s_hits, (int)G_N_ELEMENTS(s_hits));
            gtv_ui_register_themed_window(hwnd);
            if (!s_dataEmbedded)
                gtv_ui_apply_dwm_frame(hwnd, FALSE);

            UINT dpi = gtv_ui_dpi(hwnd);
            s_hEditFont = gtv_ui_make_font(12, FW_NORMAL, dpi);
            s_hEditBrush = CreateSolidBrush(gtv_ui_palette()->edit_bg);
            s_hwndKey = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"",
                                        WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL,
                                        0, 0, 100, 24, hwnd, (HMENU)(INT_PTR)IDC_EDIT_KEY,
                                        GetModuleHandle(NULL), NULL);
            s_hwndVal = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"",
                                        WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL,
                                        0, 0, 100, 24, hwnd, (HMENU)(INT_PTR)IDC_EDIT_VALUE,
                                        GetModuleHandle(NULL), NULL);
            SendMessageW(s_hwndKey, WM_SETFONT, (WPARAM)s_hEditFont, TRUE);
            SendMessageW(s_hwndVal, WM_SETFONT, (WPARAM)s_hEditFont, TRUE);
            SendMessageW(s_hwndKey, EM_LIMITTEXT, 255, 0);
            SendMessageW(s_hwndVal, EM_LIMITTEXT, 1023, 0);
            DragAcceptFiles(hwnd, TRUE);
            return 0;
        }
        case WM_DROPFILES:
            on_drop_gif_files(hwnd, (HDROP)wParam);
            return 0;
        case WM_GTV_THEME_CHANGED:
            data_apply_theme(hwnd);
            return 0;
        case WM_GTV_GIF_PACK_DONE:
            clear_gif_thumbs();
            gtv_ui_list_reset(&s_list);
            if (lParam == 0) {
                gchar *msg = g_strdup_printf(gtv_i18n("Đã tải bộ GIF Dev (%u phím tắt mới).",
                                                      "Dev GIF pack downloaded (%u new shortcuts)."),
                                             (guint)wParam);
                gtv_ui_toast_show(&s_toast, hwnd, TIMER_DATA_TOAST, msg, GTV_UI_TOAST_SUCCESS, 2800);
                g_free(msg);
            } else {
                gtv_ui_toast_show(&s_toast, hwnd, TIMER_DATA_TOAST,
                                  gtv_i18n("Không tải được bộ GIF từ GitHub. Kiểm tra mạng/proxy rồi thử lại.",
                                           "Could not download the GIF pack from GitHub. Check network/proxy and retry."),
                                  GTV_UI_TOAST_ERROR, 3500);
            }
            InvalidateRect(hwnd, NULL, FALSE);
            return 0;
        case WM_TIMER:
            if (wParam == TIMER_DATA_TOAST) {
                gtv_ui_toast_tick(&s_toast, hwnd, TIMER_DATA_TOAST);
                return 0;
            }
            break;
        case WM_CTLCOLOREDIT: {
            HDC hdc = (HDC)wParam;
            const GtvUiPalette *pal = gtv_ui_palette();
            SetTextColor(hdc, pal->text_primary);
            SetBkColor(hdc, pal->edit_bg);
            return (LRESULT)s_hEditBrush;
        }
        case WM_SIZE: {
            RECT cr;
            GetClientRect(hwnd, &cr);
            layout_edits(hwnd, cr.right, cr.bottom);
            InvalidateRect(hwnd, NULL, FALSE);
            return 0;
        }
        case WM_GETMINMAXINFO: {
            MINMAXINFO *mmi = (MINMAXINFO *)lParam;
            UINT dpi = gtv_ui_dpi(hwnd);
            RECT r = { 0, 0, dsc(480, dpi), dsc(420, dpi) };
            AdjustWindowRectEx(&r, WS_OVERLAPPEDWINDOW, FALSE, 0);
            mmi->ptMinTrackSize.x = r.right - r.left;
            mmi->ptMinTrackSize.y = r.bottom - r.top;
            return 0;
        }
        case WM_ERASEBKGND:
            return 1;
        case WM_PAINT: {
            PAINTSTRUCT ps;
            HDC hdc = BeginPaint(hwnd, &ps);
            RECT cr;
            GetClientRect(hwnd, &cr);
            if (cr.right > 0 && cr.bottom > 0)
                paint_data_window(hwnd, hdc, cr.right, cr.bottom);
            EndPaint(hwnd, &ps);
            return 0;
        }
        case WM_LBUTTONDOWN: {
            POINT pt = { (short)LOWORD(lParam), (short)HIWORD(lParam) };
            if (gtv_ui_list_sb_down(&s_list, hwnd, pt)) {
                InvalidateRect(hwnd, NULL, FALSE);
                return 0;
            }
            break;
        }
        case WM_MOUSEWHEEL: {
            if (gtv_ui_list_wheel(&s_list, GET_WHEEL_DELTA_WPARAM(wParam), 40))
                InvalidateRect(hwnd, NULL, FALSE);
            return 0;
        }
        case WM_MOUSEMOVE: {
            TRACKMOUSEEVENT tme = { sizeof(tme), TME_LEAVE, hwnd, 0 };
            TrackMouseEvent(&tme);
            POINT pt = { (short)LOWORD(lParam), (short)HIWORD(lParam) };
            if (gtv_ui_list_sb_move(&s_list, pt)) {
                InvalidateRect(hwnd, NULL, FALSE);
                return 0;
            }
            int hid = d_find_hit(pt);
            if (hid != s_hoverId) {
                s_hoverId = hid;
                InvalidateRect(hwnd, NULL, FALSE);
            }
            SetCursor(LoadCursorW(NULL, (LPCWSTR)(hid != HIT_DATA_NONE ? IDC_HAND : IDC_ARROW)));
            return 0;
        }
        case WM_MOUSELEAVE:
            if (s_hoverId != HIT_DATA_NONE) {
                s_hoverId = HIT_DATA_NONE;
                InvalidateRect(hwnd, NULL, FALSE);
            }
            return 0;
        case WM_LBUTTONUP: {
            if (gtv_ui_list_sb_up(&s_list)) return 0;
            POINT pt = { (short)LOWORD(lParam), (short)HIWORD(lParam) };
            int hid = d_find_hit(pt);
            if (hid == HIT_DATA_MACRO || hid == HIT_DATA_EMOJI || hid == HIT_DATA_GIF) {
                int tab = (hid == HIT_DATA_GIF) ? DATA_TAB_GIF
                        : (hid == HIT_DATA_EMOJI) ? DATA_TAB_EMOJI : DATA_TAB_MACRO;
                if (tab != s_dataTab) {
                    s_dataTab = tab;
                    gtv_ui_list_reset(&s_list);
                    set_edit_text(s_hwndKey, "");
                    set_edit_text(s_hwndVal, "");
                    RECT cr;
                    GetClientRect(hwnd, &cr);
                    layout_edits(hwnd, cr.right, cr.bottom);
                    InvalidateRect(hwnd, NULL, FALSE);
                }
            } else if (hid == HIT_DATA_SAVE) {
                on_save(hwnd);
            } else if (hid == HIT_DATA_PICK_GIF) {
                on_pick_gif(hwnd);
            } else if (hid == HIT_DATA_DL_GIF) {
                if (!gtv_gif_pack_downloading()) {
                    gtv_gif_pack_download_async(hwnd, WM_GTV_GIF_PACK_DONE);
                    gtv_ui_toast_show(&s_toast, hwnd, TIMER_DATA_TOAST,
                                      gtv_i18n("Đang tải bộ GIF Dev từ GitHub...", "Downloading Dev GIF pack from GitHub..."),
                                      GTV_UI_TOAST_INFO, 2500);
                    InvalidateRect(hwnd, NULL, FALSE);
                }
            } else if (hid == HIT_DATA_DELETE) {
                on_delete(hwnd);
            } else if (hid == HIT_DATA_FOLDER) {
                on_folder();
            } else if (hid == HIT_DATA_CLOSE) {
                DestroyWindow(hwnd);
            } else if (hid >= HIT_DATA_ROW_BASE) {
                int idx = hid - HIT_DATA_ROW_BASE;
                const gchar *k = NULL, *v = NULL;
                if (data_tab_get((guint)idx, &k, &v)) {
                    s_list.selected = idx;
                    set_edit_text(s_hwndKey, k ? k : "");
                    set_edit_text(s_hwndVal, v ? v : "");
                    InvalidateRect(hwnd, NULL, FALSE);
                }
            }
            return 0;
        }
        case WM_KEYDOWN:
            if (wParam == VK_ESCAPE) {
                DestroyWindow(hwnd);
                return 0;
            }
            break;
        case WM_DESTROY:
            gtv_ui_toast_clear(&s_toast, hwnd, TIMER_DATA_TOAST);
            gtv_ui_unregister_themed_window(hwnd);
            s_hwndData = NULL;
            s_dataEmbedded = FALSE;
            s_hwndKey = NULL;
            s_hwndVal = NULL;
            clear_gif_thumbs();
            release_d2d();
            if (s_hEditFont) { DeleteObject(s_hEditFont); s_hEditFont = NULL; }
            if (s_hEditBrush) { DeleteObject(s_hEditBrush); s_hEditBrush = NULL; }
            gtv_ui_gdip_release();
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

static void data_register_class(HINSTANCE hinst) {
    WNDCLASSEXW wc = {0};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = DataWndProc;
    wc.hInstance = hinst;
    wc.hIcon = LoadIconW(hinst, MAKEINTRESOURCEW(IDI_APP_ICON));
    wc.hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
    wc.lpszClassName = L"GoTVDataWindow";
    RegisterClassExW(&wc);
}

void gtv_data_pane_sync(HWND parent, RECT area, BOOL visible) {
    if (!visible || !parent) {
        gtv_data_pane_hide();
        return;
    }
    int w = area.right - area.left;
    int h = area.bottom - area.top;
    if (w < 100 || h < 100) return;

    if (!s_hwndData || !IsWindow(s_hwndData) || !s_dataEmbedded) {
        if (s_hwndData && IsWindow(s_hwndData)) DestroyWindow(s_hwndData);
        HINSTANCE hinst = GetModuleHandle(NULL);
        data_register_class(hinst);
        s_dataEmbedded = TRUE;
        gtv_ui_list_reset(&s_list);
        s_hoverId = HIT_DATA_NONE;
        s_hwndData = CreateWindowExW(0, L"GoTVDataWindow", L"",
                                     WS_CHILD | WS_VISIBLE | WS_CLIPCHILDREN,
                                     area.left, area.top, w, h,
                                     parent, NULL, hinst, NULL);
    } else {
        MoveWindow(s_hwndData, area.left, area.top, w, h, TRUE);
        if (!IsWindowVisible(s_hwndData))
            ShowWindow(s_hwndData, SW_SHOW);
        InvalidateRect(s_hwndData, NULL, FALSE);
    }
}

void gtv_data_pane_hide(void) {
    if (s_hwndData && IsWindow(s_hwndData) && s_dataEmbedded && IsWindowVisible(s_hwndData))
        ShowWindow(s_hwndData, SW_HIDE);
}

void gtv_data_pane_destroy(void) {
    if (s_hwndData && IsWindow(s_hwndData) && s_dataEmbedded)
        DestroyWindow(s_hwndData);
}

void gtv_data_pane_select_tab(int tab) {
    if (tab < DATA_TAB_MACRO || tab > DATA_TAB_GIF) tab = DATA_TAB_MACRO;
    s_dataTab = tab;
    gtv_ui_list_reset(&s_list);
    if (s_hwndKey) set_edit_text(s_hwndKey, "");
    if (s_hwndVal) set_edit_text(s_hwndVal, "");
    if (s_hwndData && IsWindow(s_hwndData)) {
        RECT cr;
        GetClientRect(s_hwndData, &cr);
        layout_edits(s_hwndData, cr.right, cr.bottom);
        InvalidateRect(s_hwndData, NULL, FALSE);
    }
}

void gtv_data_show(HWND parent) {
    gtv_setup_show_data(parent, GTV_DATA_TAB_MACRO);
}
