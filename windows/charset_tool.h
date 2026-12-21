#ifndef GTV_WINDOWS_CHARSET_TOOL_H
#define GTV_WINDOWS_CHARSET_TOOL_H

#include <windows.h>
#include "win_ui.h"

/* Reserved hit-ID range for the embedded Charset & Font pane inside setup.c */
#define HIT_CT_BASE            2000
#define HIT_CT_MAX             4999
#define IDC_CT_INPUT_EDIT      2901
#define IDC_CT_OUTPUT_EDIT     2902
#define IDC_CT_FONT_SEARCH     2903
#define TIMER_CT_TOAST         4101

void     gtv_charset_pane_init(HWND parent);
void     gtv_charset_pane_destroy(HWND parent);
void     gtv_charset_pane_hide(HWND parent);
void     gtv_charset_pane_theme_changed(HWND parent);

void     gtv_charset_pane_paint(HWND parent, GpGraphics *g, HDC mem,
                                const GtvUiPalette *pal, GtvUiHitList *hits,
                                int hover_id, RECT area,
                                HFONT f_card, HFONT f_sub, HFONT f_btn, HFONT f_nav,
                                UINT dpi);

gboolean gtv_charset_pane_handle_hit(HWND parent, int hit_id);
gboolean gtv_charset_pane_mousedown(HWND parent, POINT pt);
gboolean gtv_charset_pane_mousemove(HWND parent, POINT pt);
gboolean gtv_charset_pane_mouseup(HWND parent, POINT pt, int hit_id);
gboolean gtv_charset_pane_wheel(HWND parent, int delta);
gboolean gtv_charset_pane_keydown(HWND parent, WPARAM vk);
gboolean gtv_charset_pane_command(HWND parent, WPARAM wp);
HBRUSH   gtv_charset_pane_ctlcolor(HDC hdc, HWND ctl);
gboolean gtv_charset_pane_timer(HWND parent, WPARAM timer_id);

void WINAPI gtv_charset_tool_show(HWND owner);

#endif
