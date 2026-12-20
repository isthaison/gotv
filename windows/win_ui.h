#ifndef GTV_WIN_UI_H
#define GTV_WIN_UI_H

#include <windows.h>
#include <glib.h>

/* ---- Shared GDI+ flat C API types ---- */
typedef struct GpGraphics GpGraphics;
typedef struct GpBrush GpBrush;
typedef struct GpSolidFill GpSolidFill;
typedef struct GpPen GpPen;
typedef struct GpPath GpPath;
typedef float REAL;
typedef DWORD ARGB;
typedef int GpStatus;

/* ---- Shared design tokens ---- */
#define GTV_UI_RADIUS_CARD     10
#define GTV_UI_RADIUS_BTN      6
#define GTV_UI_RADIUS_ROW      5
#define GTV_UI_RADIUS_DROPDOWN 8

/* Sent to registered themed windows when Dark/Light theme changes. */
#define WM_GTV_THEME_CHANGED (WM_APP + 90)

typedef struct {
    BOOL     dark;
    ARGB     sidebar;
    ARGB     bg;
    ARGB     divider;
    ARGB     nav_active;
    ARGB     nav_hover;
    ARGB     accent;
    ARGB     accent_hover;
    ARGB     accent_border;
    ARGB     card;
    ARGB     card_border;
    ARGB     toggle_off;
    ARGB     toggle_off_hover;
    ARGB     toggle_knob;
    ARGB     btn_bg;
    ARGB     btn_hover;
    ARGB     btn_border;
    COLORREF bg_rgb;
    COLORREF surface_rgb;
    COLORREF edit_bg;
    COLORREF text_primary;
    COLORREF text_secondary;
    COLORREF text_muted;
    COLORREF caption_rgb;          /* sidebar-style window caption */
    COLORREF caption_content_rgb;  /* content-only window caption */
} GtvUiPalette;

/* ---- Theme & Palette ---- */
const GtvUiPalette *gtv_ui_palette(void);
BOOL                gtv_ui_is_dark(void);
COLORREF            gtv_ui_argb_to_rgb(ARGB argb);
ARGB                gtv_ui_rgb_to_argb(COLORREF rgb);
HBRUSH              gtv_ui_bg_brush(void);

/* Live theme sync across open GoTV windows. */
void gtv_ui_register_themed_window(HWND hwnd);
void gtv_ui_unregister_themed_window(HWND hwnd);
void gtv_ui_broadcast_theme_changed(void);

/* ---- DPI, Window & Typography ---- */
UINT  gtv_ui_dpi(HWND hwnd);
int   gtv_ui_scale(int px, UINT dpi);
int   gtv_ui_scale_hwnd(int px, HWND hwnd);
HFONT gtv_ui_make_font(int pt_px, int weight, UINT dpi);
HFONT gtv_ui_make_font_face(int pt_px, int weight, UINT dpi, const wchar_t *face);
void  gtv_ui_apply_dwm_frame(HWND hwnd, BOOL use_sidebar_caption);
void  gtv_ui_apply_popup_corner(HWND hwnd);
void  gtv_ui_apply_control_theme(HWND hwnd);
void  gtv_ui_center_rect(int w, int h, int *out_x, int *out_y);

/* ---- GDI+ lifecycle & double-buffered canvas ---- */
gboolean gtv_ui_gdip_acquire(void);
void     gtv_ui_gdip_release(void);

typedef struct {
    HDC         out_hdc;
    HDC         mem_dc;
    HBITMAP     bmp;
    HBITMAP     old_bmp;
    GpGraphics *g;
    int         width;
    int         height;
} GtvUiCanvas;

gboolean gtv_ui_canvas_begin(GtvUiCanvas *cv, HDC out_hdc, int cw, int ch);
void     gtv_ui_canvas_end(GtvUiCanvas *cv);

/* ---- Drawing primitives ---- */
void gtv_ui_fill_round_rect(GpGraphics *g, REAL x, REAL y, REAL w, REAL h,
                            REAL r, ARGB fill, ARGB border);
void gtv_ui_fill_ellipse(GpGraphics *g, REAL x, REAL y, REAL w, REAL h, ARGB fill);
void gtv_ui_draw_text_u8(HDC hdc, const char *utf8, RECT *rc,
                         COLORREF col, HFONT font, UINT fmt);
void gtv_ui_draw_text_w(HDC hdc, const wchar_t *text, RECT *rc,
                        COLORREF col, HFONT font, UINT fmt);

/* ---- Hit-testing helper for custom-painted windows ---- */
typedef struct {
    RECT     rc;
    int      id;
    gboolean enabled;
} GtvUiHit;

typedef struct {
    GtvUiHit *items;
    int       capacity;
    int       count;
} GtvUiHitList;

void gtv_ui_hit_init(GtvUiHitList *list, GtvUiHit *storage, int capacity);
void gtv_ui_hit_reset(GtvUiHitList *list);
void gtv_ui_hit_push(GtvUiHitList *list, RECT rc, int id, gboolean enabled);
int  gtv_ui_hit_find(const GtvUiHitList *list, POINT pt, int none_id);

/* ---- Reusable UI components (GDI+ custom-painted) ---- */
void gtv_ui_draw_toggle(GpGraphics *g, const GtvUiPalette *pal, RECT rc,
                        gboolean on, gboolean hovered, gboolean enabled);

void gtv_ui_draw_button(GpGraphics *g, HDC hdc, const GtvUiPalette *pal,
                        RECT rc, const char *label,
                        gboolean primary_or_active, gboolean hovered, gboolean enabled,
                        HFONT font, UINT dpi);

void gtv_ui_draw_card(GpGraphics *g, const GtvUiPalette *pal,
                      int x, int y, int w, int h, UINT dpi);

RECT gtv_ui_draw_card_frame(GpGraphics *g, HDC hdc, const GtvUiPalette *pal,
                            int x, int y, int w, int h,
                            const char *title, const char *subtitle,
                            HFONT f_title, HFONT f_sub, UINT dpi);

/* ---- Tabs component (underline, vertical sidebar) ---- */
typedef enum {
    GTV_UI_TABS_UNDERLINE = 0, /* Horizontal tab strip with bottom accent indicator */
    GTV_UI_TABS_SIDEBAR   = 1  /* Vertical sidebar nav list with optional icon + left bar */
} GtvUiTabsStyle;

typedef struct {
    const char *icon;     /* Optional UTF-8 icon (NULL for text-only tabs) */
    const char *label;    /* UTF-8 tab label */
    int         id;       /* Hit ID pushed to GtvUiHitList */
    gboolean    disabled; /* FALSE (default) = enabled */
} GtvUiTabItem;

void gtv_ui_draw_tabs(GpGraphics *g, HDC hdc, const GtvUiPalette *pal,
                      GtvUiHitList *hits, RECT bounds,
                      const GtvUiTabItem *items, int count,
                      int active_index, int hover_id,
                      GtvUiTabsStyle style, HFONT font, UINT dpi);

/* ---- Scrollable list & scrollbar helper ---- */
typedef struct {
    int      total;
    int      visible_rows;
    int      scroll_pos;
    int      selected;
    int      wheel_accum;
    RECT     sb_rc;
    gboolean sb_drag;
} GtvUiScrollList;

void     gtv_ui_list_reset(GtvUiScrollList *ls);
void     gtv_ui_list_clamp(GtvUiScrollList *ls);
void     gtv_ui_list_ensure_visible(GtvUiScrollList *ls, int index);
gboolean gtv_ui_list_wheel(GtvUiScrollList *ls, int wheel_delta, int step_px);
gboolean gtv_ui_list_sb_down(GtvUiScrollList *ls, HWND hwnd, POINT pt);
gboolean gtv_ui_list_sb_move(GtvUiScrollList *ls, POINT pt);
gboolean gtv_ui_list_sb_up(GtvUiScrollList *ls);
int      gtv_ui_list_draw_scrollbar(GpGraphics *g, const GtvUiPalette *pal,
                                    GtvUiScrollList *ls, GtvUiHitList *hits,
                                    int hit_id, int hover_id,
                                    RECT area, UINT dpi);
void     gtv_ui_list_draw_row_bg(GpGraphics *g, const GtvUiPalette *pal,
                                 RECT row_rc, gboolean selected, gboolean hovered,
                                 UINT dpi);

/* ---- Toast / inline status banner ---- */
typedef enum {
    GTV_UI_TOAST_INFO    = 0,
    GTV_UI_TOAST_SUCCESS = 1,
    GTV_UI_TOAST_WARNING = 2,
    GTV_UI_TOAST_ERROR   = 3
} GtvUiToastKind;

typedef struct {
    char           text[256];
    GtvUiToastKind kind;
    DWORD          expire_tick;
    gboolean       visible;
} GtvUiToast;

void     gtv_ui_toast_show(GtvUiToast *toast, HWND hwnd, UINT_PTR timer_id,
                           const char *utf8, GtvUiToastKind kind, UINT duration_ms);
gboolean gtv_ui_toast_tick(GtvUiToast *toast, HWND hwnd, UINT_PTR timer_id);
void     gtv_ui_toast_clear(GtvUiToast *toast, HWND hwnd, UINT_PTR timer_id);
void     gtv_ui_draw_toast(GpGraphics *g, HDC hdc, const GtvUiPalette *pal,
                           const GtvUiToast *toast, RECT area, HFONT font, UINT dpi);
void     gtv_ui_draw_toast_dc(HDC hdc, const GtvUiPalette *pal,
                              const GtvUiToast *toast, RECT area, HFONT font, UINT dpi);

/* ---- Searchable dropdown helper ---- */
typedef struct {
    gboolean        open;
    char            query[64];
    RECT            anchor_rc;
    RECT            drop_rc;
    GtvUiScrollList list;
    HWND            search_hwnd;
    HFONT           search_font;
    HBRUSH          search_brush;
    ARGB            search_brush_bg;
    WNDPROC         search_orig_proc;
    UINT            edit_ctl_id;
} GtvUiDropdown;

void     gtv_ui_dropdown_init(GtvUiDropdown *dd, UINT edit_ctl_id);
void     gtv_ui_dropdown_destroy(GtvUiDropdown *dd);
void     gtv_ui_dropdown_open(GtvUiDropdown *dd);
void     gtv_ui_dropdown_close(GtvUiDropdown *dd, HWND parent);
void     gtv_ui_dropdown_sync_edit(GtvUiDropdown *dd, HWND parent,
                                   const RECT *srch_rc, const char *placeholder_u8,
                                   UINT dpi);
gboolean gtv_ui_dropdown_handle_command(GtvUiDropdown *dd, WPARAM wp);
HBRUSH   gtv_ui_dropdown_ctlcolor(GtvUiDropdown *dd, HDC hdc, HWND ctl);
gboolean gtv_ui_dropdown_keydown(GtvUiDropdown *dd, WPARAM vk);

/* ---- Owner-draw Win32 control bridge (GDI+ anti-aliased) ---- */
void gtv_ui_enable_button_hover(HWND button_hwnd);
BOOL gtv_ui_draw_owner_button(const DRAWITEMSTRUCT *item, const GtvUiPalette *pal,
                              BOOL active_or_primary, COLORREF backdrop_rgb);
BOOL gtv_ui_draw_owner_combo(const DRAWITEMSTRUCT *item, const GtvUiPalette *pal);
void gtv_ui_draw_card_dc(HDC hdc, RECT rect, const GtvUiPalette *pal, HWND hwnd);

#endif /* GTV_WIN_UI_H */
