#include "win_ui.h"
#include "app.h"

#include <dwmapi.h>
#include <uxtheme.h>
#include <string.h>

/* ---- GDI+ flat C API prototypes (single definition for all Windows UI) ---- */
typedef struct {
    UINT32 GdiplusVersion;
    void  *DebugEventCallback;
    BOOL   SuppressBackgroundThread;
    BOOL   SuppressExternalCodecs;
} GtvGdipStartupInput;

GpStatus WINAPI GdiplusStartup(ULONG_PTR *token, const GtvGdipStartupInput *input, void *output);
void     WINAPI GdiplusShutdown(ULONG_PTR token);
GpStatus WINAPI GdipCreateFromHDC(HDC hdc, GpGraphics **graphics);
GpStatus WINAPI GdipDeleteGraphics(GpGraphics *graphics);
GpStatus WINAPI GdipSetSmoothingMode(GpGraphics *graphics, int smoothingMode);
GpStatus WINAPI GdipCreateSolidFill(ARGB color, GpSolidFill **brush);
GpStatus WINAPI GdipDeleteBrush(GpBrush *brush);
GpStatus WINAPI GdipCreatePen1(ARGB color, REAL width, int unit, GpPen **pen);
GpStatus WINAPI GdipDeletePen(GpPen *pen);
GpStatus WINAPI GdipCreatePath(int brushMode, GpPath **path);
GpStatus WINAPI GdipDeletePath(GpPath *path);
GpStatus WINAPI GdipAddPathArc(GpPath *path, REAL x, REAL y, REAL w, REAL h, REAL startAngle, REAL sweepAngle);
GpStatus WINAPI GdipClosePathFigure(GpPath *path);
GpStatus WINAPI GdipFillPath(GpGraphics *graphics, GpBrush *brush, GpPath *path);
GpStatus WINAPI GdipDrawPath(GpGraphics *graphics, GpPen *pen, GpPath *path);
GpStatus WINAPI GdipFillEllipse(GpGraphics *graphics, GpBrush *brush, REAL x, REAL y, REAL w, REAL h);

/* ---- Unified GoTV Light / Dark Palettes ----
 * Primary accent matches GoTV logo (#E53935 -> #B71C1C) and website (#B91C1C / #FAF7F2). */
static const GtvUiPalette k_dark_pal = {
    .dark                = TRUE,
    .sidebar             = 0xFF131112,
    .bg                  = 0xFF181617,
    .divider             = 0xFF2A2628,
    .nav_active          = 0xFF2C2628,
    .nav_hover           = 0xFF231F21,
    .accent              = 0xFFD32F2F,
    .accent_hover        = 0xFFE53935,
    .accent_border       = 0xFFEF5350,
    .card                = 0xFF211E20,
    .card_border         = 0xFF322D30,
    .toggle_off          = 0xFF3B3538,
    .toggle_off_hover    = 0xFF4A4346,
    .toggle_knob         = 0xFFFAF7F2,
    .btn_bg              = 0xFF2B2729,
    .btn_hover           = 0xFF383235,
    .btn_border          = 0xFF453E42,
    .bg_rgb              = RGB(0x18, 0x16, 0x17),
    .surface_rgb         = RGB(0x21, 0x1E, 0x20),
    .edit_bg             = RGB(0x1E, 0x1B, 0x1D),
    .text_primary        = RGB(0xF5, 0xF2, 0xF0),
    .text_secondary      = RGB(0xAC, 0xA3, 0xA0),
    .text_muted          = RGB(0x7E, 0x75, 0x72),
    .caption_rgb         = RGB(0x13, 0x11, 0x12),
    .caption_content_rgb = RGB(0x18, 0x16, 0x17),
};

static const GtvUiPalette k_light_pal = {
    .dark                = FALSE,
    .sidebar             = 0xFFF3EFE8,
    .bg                  = 0xFFFAF7F2,
    .divider             = 0xFFE7E5E4,
    .nav_active          = 0xFFFEE2E2,
    .nav_hover           = 0xFFECE6DC,
    .accent              = 0xFFD32F2F,
    .accent_hover        = 0xFFB71C1C,
    .accent_border       = 0xFFE53935,
    .card                = 0xFFFFFFFF,
    .card_border         = 0xFFE7E5E4,
    .toggle_off          = 0xFFD6D3D1,
    .toggle_off_hover    = 0xFFA8A29E,
    .toggle_knob         = 0xFFFFFFFF,
    .btn_bg              = 0xFFF5F5F4,
    .btn_hover           = 0xFFE7E5E4,
    .btn_border          = 0xFFD6D3D1,
    .bg_rgb              = RGB(0xFA, 0xF7, 0xF2),
    .surface_rgb         = RGB(0xFF, 0xFF, 0xFF),
    .edit_bg             = RGB(0xFF, 0xFF, 0xFF),
    .text_primary        = RGB(0x2B, 0x23, 0x20),
    .text_secondary      = RGB(0x57, 0x53, 0x4E),
    .text_muted          = RGB(0x78, 0x71, 0x6C),
    .caption_rgb         = RGB(0xF3, 0xEF, 0xE8),
    .caption_content_rgb = RGB(0xFA, 0xF7, 0xF2),
};

const GtvUiPalette *gtv_ui_palette(void) {
    return (g_app.config.ui_theme == GTV_THEME_LIGHT) ? &k_light_pal : &k_dark_pal;
}

BOOL gtv_ui_is_dark(void) {
    return g_app.config.ui_theme != GTV_THEME_LIGHT;
}

COLORREF gtv_ui_argb_to_rgb(ARGB argb) {
    return RGB((argb >> 16) & 0xFF, (argb >> 8) & 0xFF, argb & 0xFF);
}

ARGB gtv_ui_rgb_to_argb(COLORREF rgb) {
    return 0xFF000000u |
           ((ARGB)GetRValue(rgb) << 16) |
           ((ARGB)GetGValue(rgb) << 8) |
           (ARGB)GetBValue(rgb);
}

HBRUSH gtv_ui_bg_brush(void) {
    static HBRUSH s_dark_brush = NULL;
    static HBRUSH s_light_brush = NULL;
    if (gtv_ui_is_dark()) {
        if (!s_dark_brush) s_dark_brush = CreateSolidBrush(k_dark_pal.bg_rgb);
        return s_dark_brush;
    }
    if (!s_light_brush) s_light_brush = CreateSolidBrush(k_light_pal.bg_rgb);
    return s_light_brush;
}

/* ---- Registered themed windows (live Dark/Light broadcast) ---- */
static HWND s_themed_windows[16];
static int  s_themed_count = 0;

void gtv_ui_register_themed_window(HWND hwnd) {
    if (!hwnd) return;
    for (int i = 0; i < s_themed_count; i++) {
        if (s_themed_windows[i] == hwnd) return;
    }
    if (s_themed_count < (int)G_N_ELEMENTS(s_themed_windows))
        s_themed_windows[s_themed_count++] = hwnd;
}

void gtv_ui_unregister_themed_window(HWND hwnd) {
    for (int i = 0; i < s_themed_count; i++) {
        if (s_themed_windows[i] == hwnd) {
            s_themed_windows[i] = s_themed_windows[s_themed_count - 1];
            s_themed_count--;
            return;
        }
    }
}

void gtv_ui_broadcast_theme_changed(void) {
    /* Compact dead windows while notifying live ones. */
    int i = 0;
    while (i < s_themed_count) {
        HWND w = s_themed_windows[i];
        if (!w || !IsWindow(w)) {
            s_themed_windows[i] = s_themed_windows[s_themed_count - 1];
            s_themed_count--;
            continue;
        }
        SendMessageW(w, WM_GTV_THEME_CHANGED, 0, 0);
        i++;
    }
}

/* ---- DPI, Window & Typography ---- */
UINT gtv_ui_dpi(HWND hwnd) {
    typedef UINT (WINAPI *GetDpiForWindowFn)(HWND);
    static GetDpiForWindowFn fn = NULL;
    static gboolean probed = FALSE;
    if (!probed) {
        probed = TRUE;
        HMODULE u32 = GetModuleHandleW(L"user32.dll");
        if (u32) fn = (GetDpiForWindowFn)(void *)GetProcAddress(u32, "GetDpiForWindow");
    }
    if (fn && hwnd && IsWindow(hwnd)) {
        UINT d = fn(hwnd);
        if (d >= 48) return d;
    }
    HDC hdc = GetDC(hwnd);
    UINT d = hdc ? (UINT)GetDeviceCaps(hdc, LOGPIXELSY) : 96;
    if (hdc) ReleaseDC(hwnd, hdc);
    return d >= 48 ? d : 96;
}

int gtv_ui_scale(int px, UINT dpi) {
    return MulDiv(px, (int)(dpi ? dpi : 96), 96);
}

int gtv_ui_scale_hwnd(int px, HWND hwnd) {
    return gtv_ui_scale(px, gtv_ui_dpi(hwnd));
}

HFONT gtv_ui_make_font_face(int pt_px, int weight, UINT dpi, const wchar_t *face) {
    LOGFONTW lf = {0};
    lf.lfHeight = -gtv_ui_scale(pt_px, dpi);
    lf.lfWeight = weight;
    lf.lfCharSet = VIETNAMESE_CHARSET;
    lf.lfQuality = CLEARTYPE_QUALITY;
    lf.lfPitchAndFamily = DEFAULT_PITCH | FF_SWISS;
    lstrcpynW(lf.lfFaceName, (face && *face) ? face : L"Segoe UI", LF_FACESIZE);
    return CreateFontIndirectW(&lf);
}

HFONT gtv_ui_make_font(int pt_px, int weight, UINT dpi) {
    return gtv_ui_make_font_face(pt_px, weight, dpi, L"Segoe UI");
}

void gtv_ui_apply_dwm_frame(HWND hwnd, BOOL use_sidebar_caption) {
    if (!hwnd) return;
    const GtvUiPalette *pal = gtv_ui_palette();
    BOOL dark = pal->dark;
    DWORD corner = 2; /* DWMWCP_ROUND */
    COLORREF cap = use_sidebar_caption ? pal->caption_rgb : pal->caption_content_rgb;
    DwmSetWindowAttribute(hwnd, 20 /* DWMWA_USE_IMMERSIVE_DARK_MODE */, &dark, sizeof(dark));
    DwmSetWindowAttribute(hwnd, 33 /* DWMWA_WINDOW_CORNER_PREFERENCE */, &corner, sizeof(corner));
    DwmSetWindowAttribute(hwnd, 35 /* DWMWA_CAPTION_COLOR */, &cap, sizeof(cap));
}

void gtv_ui_apply_popup_corner(HWND hwnd) {
    if (!hwnd) return;
    DWORD corner = 3; /* DWMWCP_ROUNDSMALL */
    DwmSetWindowAttribute(hwnd, 33 /* DWMWA_WINDOW_CORNER_PREFERENCE */, &corner, sizeof(corner));
}

void gtv_ui_apply_control_theme(HWND hwnd) {
    if (!hwnd) return;
    SetWindowTheme(hwnd, gtv_ui_is_dark() ? L"DarkMode_Explorer" : NULL, NULL);
}

void gtv_ui_center_rect(int w, int h, int *out_x, int *out_y) {
    RECT desk = {0};
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &desk, 0);
    if (out_x) *out_x = desk.left + ((desk.right - desk.left) - w) / 2;
    if (out_y) *out_y = desk.top + ((desk.bottom - desk.top) - h) / 2;
}

/* ---- Ref-counted GDI+ lifecycle ---- */
static ULONG_PTR s_gdip_token = 0;
static int       s_gdip_refs  = 0;

gboolean gtv_ui_gdip_acquire(void) {
    if (s_gdip_refs == 0) {
        GtvGdipStartupInput in = { 1, NULL, FALSE, FALSE };
        if (GdiplusStartup(&s_gdip_token, &in, NULL) != 0) {
            s_gdip_token = 0;
            return FALSE;
        }
    }
    s_gdip_refs++;
    return TRUE;
}

void gtv_ui_gdip_release(void) {
    if (s_gdip_refs <= 0) return;
    s_gdip_refs--;
    if (s_gdip_refs == 0 && s_gdip_token) {
        GdiplusShutdown(s_gdip_token);
        s_gdip_token = 0;
    }
}

/* ---- Double-buffered canvas ---- */
gboolean gtv_ui_canvas_begin(GtvUiCanvas *cv, HDC out_hdc, int cw, int ch) {
    memset(cv, 0, sizeof(*cv));
    if (!out_hdc || cw <= 0 || ch <= 0) return FALSE;
    cv->out_hdc = out_hdc;
    cv->width = cw;
    cv->height = ch;
    cv->mem_dc = CreateCompatibleDC(out_hdc);
    if (!cv->mem_dc) return FALSE;
    cv->bmp = CreateCompatibleBitmap(out_hdc, cw, ch);
    if (!cv->bmp) {
        DeleteDC(cv->mem_dc);
        cv->mem_dc = NULL;
        return FALSE;
    }
    cv->old_bmp = (HBITMAP)SelectObject(cv->mem_dc, cv->bmp);
    GdipCreateFromHDC(cv->mem_dc, &cv->g);
    if (cv->g) GdipSetSmoothingMode(cv->g, 4 /* SmoothingModeAntiAlias */);
    return TRUE;
}

void gtv_ui_canvas_end(GtvUiCanvas *cv) {
    if (!cv || !cv->mem_dc) return;
    if (cv->g) {
        GdipDeleteGraphics(cv->g);
        cv->g = NULL;
    }
    BitBlt(cv->out_hdc, 0, 0, cv->width, cv->height, cv->mem_dc, 0, 0, SRCCOPY);
    if (cv->old_bmp) SelectObject(cv->mem_dc, cv->old_bmp);
    if (cv->bmp) DeleteObject(cv->bmp);
    DeleteDC(cv->mem_dc);
    memset(cv, 0, sizeof(*cv));
}

/* ---- Drawing primitives ---- */
static void add_round_rect_path(GpPath *path, REAL x, REAL y, REAL w, REAL h, REAL r) {
    REAL d = r * 2.0f;
    if (d > w) d = w;
    if (d > h) d = h;
    if (d <= 0.5f) {
        GdipAddPathArc(path, x, y, 1.0f, 1.0f, 180.0f, 90.0f);
        GdipAddPathArc(path, x + w - 1.0f, y, 1.0f, 1.0f, 270.0f, 90.0f);
        GdipAddPathArc(path, x + w - 1.0f, y + h - 1.0f, 1.0f, 1.0f, 0.0f, 90.0f);
        GdipAddPathArc(path, x, y + h - 1.0f, 1.0f, 1.0f, 90.0f, 90.0f);
        GdipClosePathFigure(path);
        return;
    }
    GdipAddPathArc(path, x, y, d, d, 180.0f, 90.0f);
    GdipAddPathArc(path, x + w - d, y, d, d, 270.0f, 90.0f);
    GdipAddPathArc(path, x + w - d, y + h - d, d, d, 0.0f, 90.0f);
    GdipAddPathArc(path, x, y + h - d, d, d, 90.0f, 90.0f);
    GdipClosePathFigure(path);
}

void gtv_ui_fill_round_rect(GpGraphics *g, REAL x, REAL y, REAL w, REAL h,
                            REAL r, ARGB fill, ARGB border) {
    if (!g || w <= 0.0f || h <= 0.0f) return;
    GpPath *path = NULL;
    if (GdipCreatePath(0, &path) != 0 || !path) return;
    add_round_rect_path(path, x, y, w, h, r);
    if ((fill >> 24) != 0) {
        GpSolidFill *br = NULL;
        if (GdipCreateSolidFill(fill, &br) == 0 && br) {
            GdipFillPath(g, (GpBrush *)br, path);
            GdipDeleteBrush((GpBrush *)br);
        }
    }
    if ((border >> 24) != 0) {
        GpPen *pen = NULL;
        if (GdipCreatePen1(border, 1.0f, 2 /* UnitPixel */, &pen) == 0 && pen) {
            GdipDrawPath(g, pen, path);
            GdipDeletePen(pen);
        }
    }
    GdipDeletePath(path);
}

void gtv_ui_fill_ellipse(GpGraphics *g, REAL x, REAL y, REAL w, REAL h, ARGB fill) {
    if (!g || (fill >> 24) == 0) return;
    GpSolidFill *br = NULL;
    if (GdipCreateSolidFill(fill, &br) == 0 && br) {
        GdipFillEllipse(g, (GpBrush *)br, x, y, w, h);
        GdipDeleteBrush((GpBrush *)br);
    }
}

void gtv_ui_draw_text_w(HDC hdc, const wchar_t *text, RECT *rc,
                        COLORREF col, HFONT font, UINT fmt) {
    if (!text || !*text || !rc) return;
    HFONT oldf = font ? (HFONT)SelectObject(hdc, font) : NULL;
    SetTextColor(hdc, col);
    SetBkMode(hdc, TRANSPARENT);
    DrawTextW(hdc, text, -1, rc, fmt | DT_NOPREFIX);
    if (oldf) SelectObject(hdc, oldf);
}

void gtv_ui_draw_text_u8(HDC hdc, const char *utf8, RECT *rc,
                         COLORREF col, HFONT font, UINT fmt) {
    if (!utf8 || !*utf8 || !rc) return;
    gunichar2 *w = g_utf8_to_utf16(utf8, -1, NULL, NULL, NULL);
    if (!w) return;
    gtv_ui_draw_text_w(hdc, (const wchar_t *)w, rc, col, font, fmt);
    g_free(w);
}

/* ---- Hit-testing helper ---- */
void gtv_ui_hit_init(GtvUiHitList *list, GtvUiHit *storage, int capacity) {
    if (!list) return;
    list->items = storage;
    list->capacity = capacity;
    list->count = 0;
}

void gtv_ui_hit_reset(GtvUiHitList *list) {
    if (list) list->count = 0;
}

void gtv_ui_hit_push(GtvUiHitList *list, RECT rc, int id, gboolean enabled) {
    if (!list || !list->items || list->count >= list->capacity) return;
    list->items[list->count++] = (GtvUiHit){ rc, id, enabled };
}

int gtv_ui_hit_find(const GtvUiHitList *list, POINT pt, int none_id) {
    if (!list || !list->items) return none_id;
    for (int i = list->count - 1; i >= 0; i--) {
        if (list->items[i].enabled && PtInRect(&list->items[i].rc, pt))
            return list->items[i].id;
    }
    return none_id;
}

/* ---- Reusable UI components ---- */
void gtv_ui_draw_toggle(GpGraphics *g, const GtvUiPalette *pal, RECT rc,
                        gboolean on, gboolean hovered, gboolean enabled) {
    REAL x = (REAL)rc.left;
    REAL y = (REAL)rc.top;
    REAL w = (REAL)(rc.right - rc.left);
    REAL h = (REAL)(rc.bottom - rc.top);
    REAL r = h / 2.0f;
    ARGB bg = on ? (hovered ? pal->accent_hover : pal->accent)
                 : (hovered ? pal->toggle_off_hover : pal->toggle_off);
    if (!enabled) bg = pal->toggle_off;
    gtv_ui_fill_round_rect(g, x, y, w, h, r, bg, 0);

    REAL pad = h * 0.16f;
    REAL kd = h - pad * 2.0f;
    REAL kx = on ? (x + w - pad - kd) : (x + pad);
    gtv_ui_fill_ellipse(g, kx, y + pad, kd, kd, enabled ? pal->toggle_knob : 0xFFA8A29E);
}

void gtv_ui_draw_button(GpGraphics *g, HDC hdc, const GtvUiPalette *pal,
                        RECT rc, const char *label,
                        gboolean primary_or_active, gboolean hovered, gboolean enabled,
                        HFONT font, UINT dpi) {
    gboolean hov = enabled && hovered;
    ARGB bg = primary_or_active ? (hov ? pal->accent_hover : pal->accent)
                                : (hov ? pal->btn_hover : pal->btn_bg);
    ARGB bd = primary_or_active ? pal->accent_border : pal->btn_border;
    if (!enabled) {
        bg = pal->btn_bg;
        bd = pal->card_border;
    }
    gtv_ui_fill_round_rect(g, (REAL)rc.left, (REAL)rc.top,
                           (REAL)(rc.right - rc.left), (REAL)(rc.bottom - rc.top),
                           (REAL)gtv_ui_scale(GTV_UI_RADIUS_BTN, dpi), bg, bd);
    COLORREF tc = !enabled          ? pal->text_muted
                : primary_or_active ? RGB(0xFF, 0xFF, 0xFF)
                                    : pal->text_primary;
    RECT trc = rc;
    gtv_ui_draw_text_u8(hdc, label, &trc, tc, font, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
}

void gtv_ui_draw_card(GpGraphics *g, const GtvUiPalette *pal,
                      int x, int y, int w, int h, UINT dpi) {
    gtv_ui_fill_round_rect(g, (REAL)x, (REAL)y, (REAL)w, (REAL)h,
                           (REAL)gtv_ui_scale(GTV_UI_RADIUS_CARD, dpi),
                           pal->card, pal->card_border);
}

RECT gtv_ui_draw_card_frame(GpGraphics *g, HDC hdc, const GtvUiPalette *pal,
                            int x, int y, int w, int h,
                            const char *title, const char *subtitle,
                            HFONT f_title, HFONT f_sub, UINT dpi) {
    gtv_ui_draw_card(g, pal, x, y, w, h, dpi);
    int pad = gtv_ui_scale(16, dpi);
    int right_reserve = gtv_ui_scale(180, dpi);
    if (subtitle && *subtitle) {
        RECT t1 = { x + pad, y + gtv_ui_scale(10, dpi), x + w - right_reserve, y + gtv_ui_scale(32, dpi) };
        gtv_ui_draw_text_u8(hdc, title, &t1, pal->text_primary, f_title,
                            DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
        RECT t2 = { x + pad, y + gtv_ui_scale(32, dpi), x + w - right_reserve, y + h - gtv_ui_scale(8, dpi) };
        gtv_ui_draw_text_u8(hdc, subtitle, &t2, pal->text_secondary, f_sub,
                            DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
    } else {
        RECT t1 = { x + pad, y, x + w - right_reserve, y + h };
        gtv_ui_draw_text_u8(hdc, title, &t1, pal->text_primary, f_title,
                            DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
    }
    RECT card = { x, y, x + w, y + h };
    return card;
}

static void draw_tab_label_centered(HDC hdc, const GtvUiTabItem *it, RECT rc,
                                    COLORREF col, HFONT font) {
    if (it->icon && *it->icon && it->label && *it->label) {
        gchar *combined = g_strdup_printf("%s  %s", it->icon, it->label);
        gtv_ui_draw_text_u8(hdc, combined, &rc, col, font,
                            DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
        g_free(combined);
    } else if (it->label && *it->label) {
        gtv_ui_draw_text_u8(hdc, it->label, &rc, col, font,
                            DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
    } else if (it->icon && *it->icon) {
        gtv_ui_draw_text_u8(hdc, it->icon, &rc, col, font,
                            DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    }
}

void gtv_ui_draw_tabs(GpGraphics *g, HDC hdc, const GtvUiPalette *pal,
                      GtvUiHitList *hits, RECT bounds,
                      const GtvUiTabItem *items, int count,
                      int active_index, int hover_id,
                      GtvUiTabsStyle style, HFONT font, UINT dpi) {
    if (!g || !hdc || !pal || !items || count <= 0) return;

    int bw = bounds.right - bounds.left;
    int bh = bounds.bottom - bounds.top;
    if (bw <= 0 || bh <= 0) return;

    if (style == GTV_UI_TABS_SIDEBAR) {
        int nh = gtv_ui_scale(38, dpi);
        int ngap = gtv_ui_scale(4, dpi);
        int ny = bounds.top;
        for (int i = 0; i < count; i++) {
            RECT nrc = { bounds.left, ny, bounds.right, ny + nh };
            gboolean enabled = !items[i].disabled;
            gboolean active = (i == active_index);
            gboolean hov = enabled && (hover_id == items[i].id);
            if (active || hov) {
                gtv_ui_fill_round_rect(g, (REAL)nrc.left, (REAL)nrc.top,
                                       (REAL)(nrc.right - nrc.left), (REAL)nh,
                                       (REAL)gtv_ui_scale(GTV_UI_RADIUS_BTN, dpi),
                                       active ? pal->nav_active : pal->nav_hover, 0);
            }
            if (active) {
                gtv_ui_fill_round_rect(g, (REAL)(nrc.left + gtv_ui_scale(2, dpi)),
                                       (REAL)(nrc.top + gtv_ui_scale(9, dpi)),
                                       (REAL)gtv_ui_scale(3, dpi),
                                       (REAL)(nh - gtv_ui_scale(18, dpi)),
                                       (REAL)gtv_ui_scale(2, dpi), pal->accent, 0);
            }
            COLORREF label_col = !enabled ? pal->text_muted
                               : active   ? pal->text_primary
                                          : pal->text_secondary;
            if (items[i].icon && *items[i].icon) {
                RECT irc = { nrc.left + gtv_ui_scale(12, dpi), nrc.top,
                             nrc.left + gtv_ui_scale(34, dpi), nrc.bottom };
                COLORREF icon_col = !enabled ? pal->text_muted
                                  : active   ? RGB(0xE5, 0x39, 0x35)
                                             : pal->text_secondary;
                gtv_ui_draw_text_u8(hdc, items[i].icon, &irc, icon_col,
                                    font, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
                RECT trc = { nrc.left + gtv_ui_scale(38, dpi), nrc.top,
                             nrc.right - gtv_ui_scale(8, dpi), nrc.bottom };
                gtv_ui_draw_text_u8(hdc, items[i].label, &trc, label_col,
                                    font, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
            } else {
                RECT trc = { nrc.left + gtv_ui_scale(14, dpi), nrc.top,
                             nrc.right - gtv_ui_scale(8, dpi), nrc.bottom };
                gtv_ui_draw_text_u8(hdc, items[i].label, &trc, label_col,
                                    font, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
            }
            if (hits) gtv_ui_hit_push(hits, nrc, items[i].id, enabled);
            ny += nh + ngap;
        }
        return;
    }

    /* GTV_UI_TABS_UNDERLINE */
    int gap = gtv_ui_scale(4, dpi);
    int ind_h = gtv_ui_scale(2, dpi);
    if (ind_h < 2) ind_h = 2;
    int tab_w = (bw - gap * (count - 1)) / count;
    int tx = bounds.left;
    int active_left = bounds.left;
    int active_right = bounds.left;
    gboolean has_active = FALSE;
    for (int i = 0; i < count; i++) {
        int right = (i == count - 1) ? bounds.right : (tx + tab_w);
        RECT trc = { tx, bounds.top, right, bounds.bottom };
        gboolean enabled = !items[i].disabled;
        gboolean active = enabled && (i == active_index);
        gboolean hov = enabled && (hover_id == items[i].id);
        if (!active && hov) {
            gtv_ui_fill_round_rect(g, (REAL)trc.left, (REAL)(trc.top + gtv_ui_scale(2, dpi)),
                                   (REAL)(trc.right - trc.left),
                                   (REAL)(bh - ind_h - gtv_ui_scale(5, dpi)),
                                   (REAL)gtv_ui_scale(GTV_UI_RADIUS_BTN, dpi),
                                   pal->nav_hover, 0);
        }
        if (active) {
            int inset = gtv_ui_scale(8, dpi);
            int iw = (trc.right - trc.left) - inset * 2;
            if (iw < gtv_ui_scale(16, dpi)) {
                inset = 0;
                iw = trc.right - trc.left;
            }
            active_left = trc.left;
            active_right = trc.right;
            has_active = TRUE;
            gtv_ui_fill_round_rect(g, (REAL)(trc.left + inset),
                                   (REAL)(bounds.bottom - ind_h),
                                   (REAL)iw, (REAL)ind_h,
                                   (REAL)ind_h / 2.0f, pal->accent, 0);
        }
        COLORREF tc = !enabled        ? pal->text_muted
                    : (active || hov) ? pal->text_primary
                                      : pal->text_secondary;
        RECT label_rc = { trc.left, trc.top, trc.right, trc.bottom - ind_h - gtv_ui_scale(2, dpi) };
        draw_tab_label_centered(hdc, &items[i], label_rc, tc, font);
        if (hits) gtv_ui_hit_push(hits, trc, items[i].id, enabled);
        tx = right + gap;
    }

    /* Draw 1px baseline divider only outside the active indicator so the two lines never overlap */
    int div_y = bounds.bottom - 1;
    if (!has_active) {
        gtv_ui_fill_round_rect(g, (REAL)bounds.left, (REAL)div_y, (REAL)bw, 1.0f, 0.0f, pal->divider, 0);
    } else {
        int left_w = active_left - bounds.left;
        if (left_w > 0)
            gtv_ui_fill_round_rect(g, (REAL)bounds.left, (REAL)div_y, (REAL)left_w, 1.0f, 0.0f, pal->divider, 0);
        int right_w = bounds.right - active_right;
        if (right_w > 0)
            gtv_ui_fill_round_rect(g, (REAL)active_right, (REAL)div_y, (REAL)right_w, 1.0f, 0.0f, pal->divider, 0);
    }
}

/* ---- Scrollable list & scrollbar helper ---- */
void gtv_ui_list_reset(GtvUiScrollList *ls) {
    if (!ls) return;
    memset(ls, 0, sizeof(*ls));
    ls->selected = -1;
    ls->visible_rows = 1;
}

void gtv_ui_list_clamp(GtvUiScrollList *ls) {
    if (!ls) return;
    if (ls->visible_rows < 1) ls->visible_rows = 1;
    int max_sc = ls->total > ls->visible_rows ? ls->total - ls->visible_rows : 0;
    if (ls->scroll_pos > max_sc) ls->scroll_pos = max_sc;
    if (ls->scroll_pos < 0) ls->scroll_pos = 0;
}

void gtv_ui_list_ensure_visible(GtvUiScrollList *ls, int index) {
    if (!ls || index < 0) return;
    if (ls->visible_rows < 1) ls->visible_rows = 1;
    if (index < ls->scroll_pos)
        ls->scroll_pos = index;
    else if (index >= ls->scroll_pos + ls->visible_rows)
        ls->scroll_pos = index - ls->visible_rows + 1;
    gtv_ui_list_clamp(ls);
}

gboolean gtv_ui_list_wheel(GtvUiScrollList *ls, int wheel_delta, int step_px) {
    if (!ls || ls->total <= ls->visible_rows) return FALSE;
    if (step_px <= 0) step_px = 40;
    int prev = ls->scroll_pos;
    ls->wheel_accum += wheel_delta;
    while (ls->wheel_accum >= step_px) {
        ls->scroll_pos--;
        ls->wheel_accum -= step_px;
    }
    while (ls->wheel_accum <= -step_px) {
        ls->scroll_pos++;
        ls->wheel_accum += step_px;
    }
    gtv_ui_list_clamp(ls);
    return ls->scroll_pos != prev;
}

static void list_scroll_from_y(GtvUiScrollList *ls, int py) {
    int max_sc = ls->total > ls->visible_rows ? ls->total - ls->visible_rows : 0;
    if (max_sc <= 0) {
        ls->scroll_pos = 0;
        return;
    }
    int track_h = ls->sb_rc.bottom - ls->sb_rc.top;
    if (track_h <= 0) return;
    int rel = py - ls->sb_rc.top;
    if (rel < 0) rel = 0;
    if (rel > track_h) rel = track_h;
    ls->scroll_pos = (rel * max_sc + track_h / 2) / track_h;
    gtv_ui_list_clamp(ls);
}

gboolean gtv_ui_list_sb_down(GtvUiScrollList *ls, HWND hwnd, POINT pt) {
    if (!ls || IsRectEmpty(&ls->sb_rc) || !PtInRect(&ls->sb_rc, pt)) return FALSE;
    ls->sb_drag = TRUE;
    if (hwnd) SetCapture(hwnd);
    list_scroll_from_y(ls, pt.y);
    return TRUE;
}

gboolean gtv_ui_list_sb_move(GtvUiScrollList *ls, POINT pt) {
    if (!ls || !ls->sb_drag) return FALSE;
    list_scroll_from_y(ls, pt.y);
    return TRUE;
}

gboolean gtv_ui_list_sb_up(GtvUiScrollList *ls) {
    if (!ls || !ls->sb_drag) return FALSE;
    ls->sb_drag = FALSE;
    ReleaseCapture();
    return TRUE;
}

int gtv_ui_list_draw_scrollbar(GpGraphics *g, const GtvUiPalette *pal,
                               GtvUiScrollList *ls, GtvUiHitList *hits,
                               int hit_id, int hover_id,
                               RECT area, UINT dpi) {
    if (!g || !pal || !ls) return 0;
    gtv_ui_list_clamp(ls);
    if (ls->total <= ls->visible_rows) {
        SetRectEmpty(&ls->sb_rc);
        return 0;
    }
    int sb_w = gtv_ui_scale(6, dpi);
    int sb_pad = gtv_ui_scale(4, dpi);
    int sb_x = area.right - sb_w - sb_pad;
    int sb_y0 = area.top + gtv_ui_scale(2, dpi);
    int sb_h = (area.bottom - area.top) - gtv_ui_scale(4, dpi);
    if (sb_h < gtv_ui_scale(16, dpi)) {
        SetRectEmpty(&ls->sb_rc);
        return 0;
    }
    SetRect(&ls->sb_rc, sb_x - sb_pad, sb_y0, area.right, sb_y0 + sb_h);
    gtv_ui_fill_round_rect(g, (REAL)sb_x, (REAL)sb_y0, (REAL)sb_w, (REAL)sb_h,
                           (REAL)sb_w / 2.0f, pal->divider, 0);
    int max_sc = ls->total - ls->visible_rows;
    int th_h = (ls->visible_rows * sb_h) / ls->total;
    int min_th = gtv_ui_scale(20, dpi);
    if (th_h < min_th) th_h = min_th;
    if (th_h > sb_h) th_h = sb_h;
    int th_y = sb_y0 + (max_sc > 0 ? ((sb_h - th_h) * ls->scroll_pos) / max_sc : 0);
    ARGB th_col = (ls->sb_drag || (hit_id != 0 && hover_id == hit_id))
                  ? pal->accent : gtv_ui_rgb_to_argb(pal->text_muted);
    gtv_ui_fill_round_rect(g, (REAL)sb_x, (REAL)th_y, (REAL)sb_w, (REAL)th_h,
                           (REAL)sb_w / 2.0f, th_col, 0);
    if (hits && hit_id != 0)
        gtv_ui_hit_push(hits, ls->sb_rc, hit_id, TRUE);
    return sb_w + sb_pad * 2;
}

void gtv_ui_list_draw_row_bg(GpGraphics *g, const GtvUiPalette *pal,
                             RECT row_rc, gboolean selected, gboolean hovered,
                             UINT dpi) {
    if (!g || !pal || (!selected && !hovered)) return;
    gtv_ui_fill_round_rect(g, (REAL)row_rc.left, (REAL)row_rc.top,
                           (REAL)(row_rc.right - row_rc.left),
                           (REAL)(row_rc.bottom - row_rc.top),
                           (REAL)gtv_ui_scale(GTV_UI_RADIUS_ROW, dpi),
                           selected ? pal->nav_active : pal->nav_hover, 0);
}

/* ---- Toast / inline status banner ---- */
void gtv_ui_toast_show(GtvUiToast *toast, HWND hwnd, UINT_PTR timer_id,
                       const char *utf8, GtvUiToastKind kind, UINT duration_ms) {
    if (!toast) return;
    g_strlcpy(toast->text, utf8 ? utf8 : "", sizeof(toast->text));
    toast->kind = kind;
    toast->visible = (toast->text[0] != '\0');
    if (duration_ms == 0) duration_ms = 2400;
    toast->expire_tick = GetTickCount() + duration_ms;
    if (hwnd && IsWindow(hwnd)) {
        if (toast->visible && timer_id)
            SetTimer(hwnd, timer_id, duration_ms, NULL);
        InvalidateRect(hwnd, NULL, FALSE);
    }
}

gboolean gtv_ui_toast_tick(GtvUiToast *toast, HWND hwnd, UINT_PTR timer_id) {
    if (!toast || !toast->visible) return FALSE;
    toast->visible = FALSE;
    toast->text[0] = '\0';
    if (hwnd && IsWindow(hwnd)) {
        if (timer_id) KillTimer(hwnd, timer_id);
        InvalidateRect(hwnd, NULL, FALSE);
    }
    return TRUE;
}

void gtv_ui_toast_clear(GtvUiToast *toast, HWND hwnd, UINT_PTR timer_id) {
    if (!toast) return;
    toast->visible = FALSE;
    toast->text[0] = '\0';
    if (hwnd && IsWindow(hwnd) && timer_id)
        KillTimer(hwnd, timer_id);
}

void gtv_ui_draw_toast(GpGraphics *g, HDC hdc, const GtvUiPalette *pal,
                       const GtvUiToast *toast, RECT area, HFONT font, UINT dpi) {
    if (!g || !hdc || !pal || !toast || !toast->visible || !toast->text[0]) return;
    ARGB bg, bd;
    COLORREF fg;
    switch (toast->kind) {
        case GTV_UI_TOAST_SUCCESS:
            bg = pal->dark ? 0xFF193224 : 0xFFDCFCE7;
            bd = pal->dark ? 0xFF2E7D4F : 0xFF86EFAC;
            fg = pal->dark ? RGB(0xB8, 0xF3, 0xCE) : RGB(0x14, 0x53, 0x2D);
            break;
        case GTV_UI_TOAST_WARNING:
            bg = pal->dark ? 0xFF332816 : 0xFFFEF3C7;
            bd = pal->dark ? 0xFFB47818 : 0xFFFCD34D;
            fg = pal->dark ? RGB(0xFD, 0xE6, 0x8A) : RGB(0x78, 0x35, 0x0F);
            break;
        case GTV_UI_TOAST_ERROR:
            bg = pal->dark ? 0xFF3B1A1C : 0xFFFEE2E2;
            bd = pal->accent_border;
            fg = pal->dark ? RGB(0xFE, 0xCA, 0xCA) : RGB(0x99, 0x1B, 0x1B);
            break;
        default:
            bg = pal->card;
            bd = pal->card_border;
            fg = pal->text_primary;
            break;
    }
    int w = area.right - area.left;
    int h = area.bottom - area.top;
    if (w <= 0 || h <= 0) return;
    gtv_ui_fill_round_rect(g, (REAL)area.left, (REAL)area.top, (REAL)w, (REAL)h,
                           (REAL)gtv_ui_scale(GTV_UI_RADIUS_BTN, dpi), bg, bd);
    RECT trc = { area.left + gtv_ui_scale(10, dpi), area.top,
                 area.right - gtv_ui_scale(10, dpi), area.bottom };
    gtv_ui_draw_text_u8(hdc, toast->text, &trc, fg, font,
                        DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
}

void gtv_ui_draw_toast_dc(HDC hdc, const GtvUiPalette *pal,
                          const GtvUiToast *toast, RECT area, HFONT font, UINT dpi) {
    if (!hdc || !pal || !toast || !toast->visible || !toast->text[0]) return;
    GpGraphics *g = NULL;
    if (GdipCreateFromHDC(hdc, &g) == 0 && g) {
        GdipSetSmoothingMode(g, 4);
        gtv_ui_draw_toast(g, hdc, pal, toast, area, font, dpi);
        GdipDeleteGraphics(g);
    }
}

/* ---- Searchable dropdown helper ---- */
static const wchar_t k_prop_dd_orig[] = L"GtvUiDdOrigProc";

static LRESULT CALLBACK dd_search_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    WNDPROC orig = (WNDPROC)GetPropW(hwnd, k_prop_dd_orig);
    if (msg == WM_KEYDOWN) {
        if (wp == VK_ESCAPE || wp == VK_UP || wp == VK_DOWN ||
            wp == VK_PRIOR || wp == VK_NEXT) {
            return SendMessageW(GetParent(hwnd), WM_KEYDOWN, wp, lp);
        }
    } else if (msg == WM_MOUSEWHEEL) {
        return SendMessageW(GetParent(hwnd), WM_MOUSEWHEEL, wp, lp);
    } else if (msg == WM_NCDESTROY) {
        RemovePropW(hwnd, k_prop_dd_orig);
        if (orig) SetWindowLongPtrW(hwnd, GWLP_WNDPROC, (LONG_PTR)orig);
    }
    return orig ? CallWindowProcW(orig, hwnd, msg, wp, lp)
                : DefWindowProcW(hwnd, msg, wp, lp);
}

void gtv_ui_dropdown_init(GtvUiDropdown *dd, UINT edit_ctl_id) {
    if (!dd) return;
    memset(dd, 0, sizeof(*dd));
    gtv_ui_list_reset(&dd->list);
    dd->edit_ctl_id = edit_ctl_id;
}

void gtv_ui_dropdown_destroy(GtvUiDropdown *dd) {
    if (!dd) return;
    dd->open = FALSE;
    dd->search_hwnd = NULL;
    dd->search_orig_proc = NULL;
    if (dd->search_font) { DeleteObject(dd->search_font); dd->search_font = NULL; }
    if (dd->search_brush) { DeleteObject(dd->search_brush); dd->search_brush = NULL; }
}

void gtv_ui_dropdown_open(GtvUiDropdown *dd) {
    if (!dd) return;
    dd->open = TRUE;
    dd->list.scroll_pos = 0;
    dd->list.wheel_accum = 0;
    dd->list.sb_drag = FALSE;
    dd->query[0] = '\0';
    if (dd->search_hwnd) SetWindowTextW(dd->search_hwnd, L"");
}

void gtv_ui_dropdown_close(GtvUiDropdown *dd, HWND parent) {
    if (!dd) return;
    dd->open = FALSE;
    dd->query[0] = '\0';
    dd->list.sb_drag = FALSE;
    if (dd->search_hwnd) {
        SetWindowTextW(dd->search_hwnd, L"");
        ShowWindow(dd->search_hwnd, SW_HIDE);
    }
    if (parent && IsWindow(parent)) SetFocus(parent);
}

void gtv_ui_dropdown_sync_edit(GtvUiDropdown *dd, HWND parent,
                               const RECT *srch_rc, const char *placeholder_u8,
                               UINT dpi) {
    if (!dd || !parent || !IsWindow(parent)) return;
    if (!dd->open || !srch_rc) {
        if (dd->search_hwnd && IsWindowVisible(dd->search_hwnd))
            ShowWindow(dd->search_hwnd, SW_HIDE);
        return;
    }
    gboolean newly_shown = FALSE;
    if (!dd->search_hwnd) {
        dd->search_hwnd = CreateWindowExW(
            0, L"EDIT", L"", WS_CHILD | ES_AUTOHSCROLL,
            0, 0, 100, 20, parent, (HMENU)(UINT_PTR)dd->edit_ctl_id,
            GetModuleHandleW(NULL), NULL);
        if (dd->search_hwnd) {
            WNDPROC orig = (WNDPROC)SetWindowLongPtrW(
                dd->search_hwnd, GWLP_WNDPROC, (LONG_PTR)dd_search_proc);
            if (orig) SetPropW(dd->search_hwnd, k_prop_dd_orig, (HANDLE)orig);
            dd->search_orig_proc = orig;
        }
        newly_shown = TRUE;
    }
    if (!dd->search_hwnd) return;
    if (!dd->search_font) {
        dd->search_font = gtv_ui_make_font(13, FW_NORMAL, dpi);
        if (dd->search_font)
            SendMessageW(dd->search_hwnd, WM_SETFONT, (WPARAM)dd->search_font, FALSE);
    }
    if (placeholder_u8) {
        gunichar2 *wph = g_utf8_to_utf16(placeholder_u8, -1, NULL, NULL, NULL);
        if (wph) {
            SendMessageW(dd->search_hwnd, 0x1501 /* EM_SETCUEBANNER */, TRUE, (LPARAM)wph);
            g_free(wph);
        }
    }
    int fh = gtv_ui_scale(18, dpi);
    int ex = srch_rc->left + gtv_ui_scale(8, dpi);
    int er = srch_rc->right - (dd->query[0] ? gtv_ui_scale(28, dpi) : gtv_ui_scale(8, dpi));
    int ey = srch_rc->top + ((srch_rc->bottom - srch_rc->top) - fh) / 2;
    if (er < ex + 20) er = ex + 20;
    MoveWindow(dd->search_hwnd, ex, ey, er - ex, fh, TRUE);
    if (!IsWindowVisible(dd->search_hwnd)) {
        ShowWindow(dd->search_hwnd, SW_SHOW);
        newly_shown = TRUE;
    }
    if (newly_shown) SetFocus(dd->search_hwnd);
}

gboolean gtv_ui_dropdown_handle_command(GtvUiDropdown *dd, WPARAM wp) {
    if (!dd || !dd->search_hwnd) return FALSE;
    if (LOWORD(wp) == dd->edit_ctl_id && HIWORD(wp) == EN_CHANGE) {
        WCHAR wbuf[64] = {0};
        GetWindowTextW(dd->search_hwnd, wbuf, G_N_ELEMENTS(wbuf));
        WideCharToMultiByte(CP_UTF8, 0, wbuf, -1, dd->query, sizeof(dd->query), NULL, NULL);
        dd->query[sizeof(dd->query) - 1] = '\0';
        dd->list.scroll_pos = 0;
        return TRUE;
    }
    return FALSE;
}

HBRUSH gtv_ui_dropdown_ctlcolor(GtvUiDropdown *dd, HDC hdc, HWND ctl) {
    if (!dd || !dd->search_hwnd || ctl != dd->search_hwnd) return NULL;
    const GtvUiPalette *pal = gtv_ui_palette();
    SetTextColor(hdc, pal->text_primary);
    SetBkColor(hdc, pal->bg_rgb);
    if (!dd->search_brush || dd->search_brush_bg != pal->bg) {
        if (dd->search_brush) DeleteObject(dd->search_brush);
        dd->search_brush = CreateSolidBrush(pal->bg_rgb);
        dd->search_brush_bg = pal->bg;
    }
    return dd->search_brush;
}

gboolean gtv_ui_dropdown_keydown(GtvUiDropdown *dd, WPARAM vk) {
    if (!dd || !dd->open) return FALSE;
    if (vk == VK_DOWN) dd->list.scroll_pos++;
    else if (vk == VK_UP) dd->list.scroll_pos--;
    else if (vk == VK_NEXT) dd->list.scroll_pos += (dd->list.visible_rows > 1 ? dd->list.visible_rows - 1 : 1);
    else if (vk == VK_PRIOR) dd->list.scroll_pos -= (dd->list.visible_rows > 1 ? dd->list.visible_rows - 1 : 1);
    else return FALSE;
    gtv_ui_list_clamp(&dd->list);
    return TRUE;
}

/* ---- Owner-draw Win32 control bridge ---- */
static const wchar_t k_prop_orig_proc[] = L"GtvUiBtnOrigProc";
static const wchar_t k_prop_hovered[]   = L"GtvUiBtnHovered";

static LRESULT CALLBACK owner_btn_hover_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    WNDPROC orig = (WNDPROC)GetPropW(hwnd, k_prop_orig_proc);
    if (msg == WM_MOUSEMOVE) {
        if (!GetPropW(hwnd, k_prop_hovered)) {
            SetPropW(hwnd, k_prop_hovered, (HANDLE)1);
            TRACKMOUSEEVENT tme = { sizeof(tme), TME_LEAVE, hwnd, 0 };
            TrackMouseEvent(&tme);
            InvalidateRect(hwnd, NULL, FALSE);
        }
    } else if (msg == WM_MOUSELEAVE) {
        if (GetPropW(hwnd, k_prop_hovered)) {
            RemovePropW(hwnd, k_prop_hovered);
            InvalidateRect(hwnd, NULL, FALSE);
        }
    } else if (msg == WM_SETCURSOR) {
        if (IsWindowEnabled(hwnd)) {
            SetCursor(LoadCursorW(NULL, (LPCWSTR)IDC_HAND));
            return TRUE;
        }
    } else if (msg == WM_NCDESTROY) {
        RemovePropW(hwnd, k_prop_hovered);
        RemovePropW(hwnd, k_prop_orig_proc);
        if (orig) SetWindowLongPtrW(hwnd, GWLP_WNDPROC, (LONG_PTR)orig);
    }
    return orig ? CallWindowProcW(orig, hwnd, msg, wp, lp)
                : DefWindowProcW(hwnd, msg, wp, lp);
}

void gtv_ui_enable_button_hover(HWND button_hwnd) {
    if (!button_hwnd || GetPropW(button_hwnd, k_prop_orig_proc)) return;
    WNDPROC orig = (WNDPROC)SetWindowLongPtrW(button_hwnd, GWLP_WNDPROC,
                                              (LONG_PTR)owner_btn_hover_proc);
    if (orig) SetPropW(button_hwnd, k_prop_orig_proc, (HANDLE)orig);
}

BOOL gtv_ui_draw_owner_button(const DRAWITEMSTRUCT *item, const GtvUiPalette *pal,
                              BOOL active_or_primary, COLORREF backdrop_rgb) {
    if (!item || item->CtlType != ODT_BUTTON || !pal) return FALSE;
    RECT rc = item->rcItem;
    int w = rc.right - rc.left;
    int h = rc.bottom - rc.top;
    if (w <= 0 || h <= 0) return TRUE;

    UINT dpi = gtv_ui_dpi(item->hwndItem);
    BOOL disabled = (item->itemState & ODS_DISABLED) != 0;
    BOOL pressed  = (item->itemState & ODS_SELECTED) != 0;
    BOOL hovered  = !disabled && (pressed || GetPropW(item->hwndItem, k_prop_hovered) != NULL);

    ARGB bg = active_or_primary ? (hovered ? pal->accent_hover : pal->accent)
                                : (hovered ? pal->btn_hover : pal->btn_bg);
    ARGB bd = active_or_primary ? pal->accent_border : pal->btn_border;
    if (disabled) {
        bg = pal->btn_bg;
        bd = pal->card_border;
    }

    GtvUiCanvas cv;
    if (gtv_ui_canvas_begin(&cv, item->hDC, w, h)) {
        HBRUSH back = CreateSolidBrush(backdrop_rgb);
        RECT local = { 0, 0, w, h };
        FillRect(cv.mem_dc, &local, back);
        DeleteObject(back);

        gtv_ui_fill_round_rect(cv.g, 0.5f, 0.5f, (REAL)w - 1.0f, (REAL)h - 1.0f,
                               (REAL)gtv_ui_scale(GTV_UI_RADIUS_BTN, dpi), bg, bd);

        COLORREF tc = disabled          ? pal->text_muted
                    : active_or_primary ? RGB(0xFF, 0xFF, 0xFF)
                                        : pal->text_primary;
        HFONT font = (HFONT)SendMessageW(item->hwndItem, WM_GETFONT, 0, 0);
        wchar_t text[256] = {0};
        GetWindowTextW(item->hwndItem, text, G_N_ELEMENTS(text));
        gtv_ui_draw_text_w(cv.mem_dc, text, &local, tc, font,
                           DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
        gtv_ui_canvas_end(&cv);
    }
    return TRUE;
}

BOOL gtv_ui_draw_owner_combo(const DRAWITEMSTRUCT *item, const GtvUiPalette *pal) {
    if (!item || item->CtlType != ODT_COMBOBOX || !pal) return FALSE;
    BOOL selected = (item->itemState & ODS_SELECTED) != 0;
    COLORREF bg_col = selected ? gtv_ui_argb_to_rgb(pal->nav_active) : pal->surface_rgb;
    HBRUSH brush = CreateSolidBrush(bg_col);
    FillRect(item->hDC, &item->rcItem, brush);
    DeleteObject(brush);

    if (item->itemID != (UINT)-1) {
        wchar_t text[256] = {0};
        SendMessageW(item->hwndItem, CB_GETLBTEXT, item->itemID, (LPARAM)text);
        RECT bounds = item->rcItem;
        bounds.left += gtv_ui_scale_hwnd(8, item->hwndItem);
        HFONT font = (HFONT)SendMessageW(item->hwndItem, WM_GETFONT, 0, 0);
        gtv_ui_draw_text_w(item->hDC, text, &bounds, pal->text_primary, font,
                           DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
        if (item->itemState & ODS_FOCUS) DrawFocusRect(item->hDC, &item->rcItem);
    }
    return TRUE;
}

void gtv_ui_draw_card_dc(HDC hdc, RECT rect, const GtvUiPalette *pal, HWND hwnd) {
    if (!hdc || !pal) return;
    int w = rect.right - rect.left;
    int h = rect.bottom - rect.top;
    if (w <= 0 || h <= 0) return;
    GpGraphics *g = NULL;
    if (GdipCreateFromHDC(hdc, &g) == 0 && g) {
        GdipSetSmoothingMode(g, 4 /* SmoothingModeAntiAlias */);
        gtv_ui_draw_card(g, pal, rect.left, rect.top, w, h, gtv_ui_dpi(hwnd));
        GdipDeleteGraphics(g);
    }
}
