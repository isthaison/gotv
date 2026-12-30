#include "suggest_overlay.h"
#include "engine.h"
#include "suggest_ipc.h"
#include "tray.h"
#include "update.h"
#include "win_ui.h"

#define COBJMACROS
#include <windows.h>
#include <shlobj.h>
#include <d2d1.h>
#include <dwrite.h>
#include <glib.h>
#include <glib/gstdio.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#define GTV_SUGGEST_OVERLAY_CLASS L"GoTVSuggestionOverlay"
#define IDT_OVERLAY_GIF_ANIM  1
#define IDT_OVERLAY_GIF_PASTE 2

/* Additional GDI+ flat C API prototypes for animated GIF thumbnails */
typedef struct GpImage GpImage;
typedef struct {
    ULONG  id;
    ULONG  length;
    WORD   type;
    VOID  *value;
} GtvGdipPropItem;

GpStatus WINAPI GdipCreateFromHDC(HDC hdc, GpGraphics **graphics);
GpStatus WINAPI GdipDeleteGraphics(GpGraphics *graphics);
GpStatus WINAPI GdipLoadImageFromFile(const WCHAR *filename, GpImage **image);
GpStatus WINAPI GdipDisposeImage(GpImage *image);
GpStatus WINAPI GdipGetImageWidth(GpImage *image, UINT *width);
GpStatus WINAPI GdipGetImageHeight(GpImage *image, UINT *height);
GpStatus WINAPI GdipDrawImageRectI(GpGraphics *graphics, GpImage *image, INT x, INT y, INT width, INT height);
GpStatus WINAPI GdipImageGetFrameCount(GpImage *image, const GUID *dimensionID, UINT *count);
GpStatus WINAPI GdipImageSelectActiveFrame(GpImage *image, const GUID *dimensionID, UINT frameIndex);
GpStatus WINAPI GdipGetPropertyItemSize(GpImage *image, ULONG propId, UINT *size);
GpStatus WINAPI GdipGetPropertyItem(GpImage *image, ULONG propId, UINT propSize, GtvGdipPropItem *buffer);

static const GUID GTV_FrameDimensionTime = {
    0x6aedbd6d, 0x3fb5, 0x418a, { 0x83, 0xa6, 0x7f, 0x45, 0x22, 0x9d, 0xc8, 0x72 }
};
#define GTV_PropertyTagFrameDelay 0x5100UL

typedef struct {
    BOOL     is_gif;
    WCHAR    label[128];
    WCHAR    path[MAX_PATH];
    GpImage *image;
    UINT     width;
    UINT     height;
    UINT     frame_count;
    UINT     frame_index;
    UINT    *delays_ms;
    DWORD    next_tick;
} OverlayGifSlot;

typedef struct {
    HWND hwnd;
    HFONT font;
    UINT font_dpi; /* DPI s_overlay.font was built for, 0 = none */
    UINT dpi;      /* DPI of the monitor the overlay currently sits on */
    DWORD source_pid;
    DWORD generation;
    DWORD count;
    DWORD selected;
    BOOL  has_gif;
    BOOL  anim_timer_on;
    WCHAR candidates[GTV_SUGGEST_IPC_MAX_CANDIDATES]
                    [GTV_SUGGEST_IPC_CANDIDATE_BYTES];
    OverlayGifSlot gifs[GTV_SUGGEST_IPC_MAX_CANDIDATES];
} GtvSuggestOverlay;

static GtvSuggestOverlay s_overlay;

static HMODULE s_hD2D1 = NULL;
static HMODULE s_hDWrite = NULL;
static ID2D1Factory *s_d2dFactory = NULL;
static IDWriteFactory *s_dwFactory = NULL;
static ID2D1DCRenderTarget *s_d2dRT = NULL;
static ID2D1SolidColorBrush *s_d2dBrush = NULL;
static IDWriteTextFormat *s_dwTextFmt = NULL;
static IDWriteTextFormat *s_dwEmojiFmt = NULL;
static UINT s_dwFmtDpi = 0;

static const GUID GTV_OVERLAY_IID_IDWriteFactory = {
    0xb859ee5a, 0xd838, 0x4b5b, { 0xa2, 0xe8, 0x1a, 0xdc, 0x7d, 0x93, 0xdb, 0x48 }
};

static void overlay_release_d2d(void) {
    if (s_dwEmojiFmt) { IDWriteTextFormat_Release(s_dwEmojiFmt); s_dwEmojiFmt = NULL; }
    if (s_dwTextFmt) { IDWriteTextFormat_Release(s_dwTextFmt); s_dwTextFmt = NULL; }
    if (s_d2dBrush) { ID2D1SolidColorBrush_Release(s_d2dBrush); s_d2dBrush = NULL; }
    if (s_d2dRT) { ID2D1DCRenderTarget_Release(s_d2dRT); s_d2dRT = NULL; }
    if (s_dwFactory) { IDWriteFactory_Release(s_dwFactory); s_dwFactory = NULL; }
    if (s_d2dFactory) { ID2D1Factory_Release(s_d2dFactory); s_d2dFactory = NULL; }
    s_dwFmtDpi = 0;
}

static BOOL overlay_ensure_d2d(UINT dpi) {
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
        if (!pfn || FAILED(pfn(DWRITE_FACTORY_TYPE_SHARED, &GTV_OVERLAY_IID_IDWriteFactory, (IUnknown **)&s_dwFactory)))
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
        D2D1_COLOR_F col = { 0.0f, 0.0f, 0.0f, 1.0f };
        if (FAILED(ID2D1DCRenderTarget_CreateSolidColorBrush(s_d2dRT, &col, NULL, &s_d2dBrush)))
            return FALSE;
    }
    if (!s_dwTextFmt || !s_dwEmojiFmt || s_dwFmtDpi != dpi) {
        if (s_dwTextFmt) { IDWriteTextFormat_Release(s_dwTextFmt); s_dwTextFmt = NULL; }
        if (s_dwEmojiFmt) { IDWriteTextFormat_Release(s_dwEmojiFmt); s_dwEmojiFmt = NULL; }
        FLOAT text_sz = (FLOAT)MulDiv(12, (int)dpi, 96);
        FLOAT emoji_sz = (FLOAT)MulDiv(16, (int)dpi, 96);
        if (FAILED(IDWriteFactory_CreateTextFormat(s_dwFactory, L"Segoe UI", NULL,
                DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                text_sz, L"", &s_dwTextFmt)))
            return FALSE;
        if (FAILED(IDWriteFactory_CreateTextFormat(s_dwFactory, L"Segoe UI Emoji", NULL,
                DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                emoji_sz, L"en-US", &s_dwEmojiFmt))) {
            IDWriteTextFormat_Release(s_dwTextFmt);
            s_dwTextFmt = NULL;
            return FALSE;
        }
        IDWriteTextFormat_SetParagraphAlignment(s_dwTextFmt, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        IDWriteTextFormat_SetWordWrapping(s_dwTextFmt, DWRITE_WORD_WRAPPING_NO_WRAP);
        IDWriteTextFormat_SetParagraphAlignment(s_dwEmojiFmt, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        IDWriteTextFormat_SetWordWrapping(s_dwEmojiFmt, DWRITE_WORD_WRAPPING_NO_WRAP);
        s_dwFmtDpi = dpi;
    }
    return TRUE;
}

static BOOL overlay_is_emoji_candidate(const WCHAR *text) {
    if (!text || !*text) return FALSE;
    for (const WCHAR *p = text; *p; ++p) {
        WCHAR ch = *p;
        if (ch >= 0xD800 && ch <= 0xDBFF) return TRUE;
        if (ch >= 0x2190 && ch <= 0x32FF) return TRUE;
        if (ch >= 0xFE00 && ch <= 0xFE0F) return TRUE;
    }
    return FALSE;
}

static void overlay_clear_gif_slot(OverlayGifSlot *slot) {
    if (!slot) return;
    if (slot->image) {
        GdipDisposeImage(slot->image);
        slot->image = NULL;
    }
    g_free(slot->delays_ms);
    memset(slot, 0, sizeof(*slot));
}

static void overlay_stop_anim_timer(void) {
    if (s_overlay.anim_timer_on && s_overlay.hwnd) {
        KillTimer(s_overlay.hwnd, IDT_OVERLAY_GIF_ANIM);
    }
    s_overlay.anim_timer_on = FALSE;
}

static void overlay_clear_all_gifs(void) {
    overlay_stop_anim_timer();
    for (DWORD i = 0; i < GTV_SUGGEST_IPC_MAX_CANDIDATES; i++)
        overlay_clear_gif_slot(&s_overlay.gifs[i]);
    s_overlay.has_gif = FALSE;
}

static void overlay_log(const gchar *fmt, ...);

static void overlay_load_gif_slot(OverlayGifSlot *slot, const gchar *label_u8, const gchar *path_u8) {
    WCHAR wlabel[128] = {0};
    WCHAR wpath[MAX_PATH] = {0};
    MultiByteToWideChar(CP_UTF8, 0, label_u8 ? label_u8 : "::gif", -1, wlabel, 127);
    MultiByteToWideChar(CP_UTF8, 0, path_u8 ? path_u8 : "", -1, wpath, MAX_PATH - 1);

    /* Keep existing GpImage animating smoothly if Up/Down kept the same GIF slot */
    if (slot->is_gif && slot->image && wcscmp(slot->path, wpath) == 0) {
        wcsncpy(slot->label, wlabel, 127);
        slot->label[127] = L'\0';
        return;
    }

    overlay_clear_gif_slot(slot);
    slot->is_gif = TRUE;
    wcsncpy(slot->label, wlabel, 127);
    wcsncpy(slot->path, wpath, MAX_PATH - 1);

    GpStatus st = wpath[0] ? GdipLoadImageFromFile(wpath, &slot->image) : -1;
    if (st != 0 || !slot->image) {
        overlay_log("gif load failed status=%d path=%s", (int)st, path_u8 ? path_u8 : "(null)");
        slot->image = NULL;
        return;
    }
    GdipGetImageWidth(slot->image, &slot->width);
    GdipGetImageHeight(slot->image, &slot->height);
    UINT frames = 1;
    if (GdipImageGetFrameCount(slot->image, &GTV_FrameDimensionTime, &frames) != 0 || frames < 1)
        frames = 1;
    slot->frame_count = frames;
    slot->frame_index = 0;
    if (frames > 1)
        GdipImageSelectActiveFrame(slot->image, &GTV_FrameDimensionTime, 0);

    if (frames > 1) {
        slot->delays_ms = g_new0(UINT, frames);
        UINT prop_sz = 0;
        if (GdipGetPropertyItemSize(slot->image, GTV_PropertyTagFrameDelay, &prop_sz) == 0 &&
            prop_sz >= sizeof(GtvGdipPropItem)) {
            GtvGdipPropItem *prop = (GtvGdipPropItem *)g_malloc0(prop_sz);
            if (GdipGetPropertyItem(slot->image, GTV_PropertyTagFrameDelay, prop_sz, prop) == 0 &&
                prop->value && prop->length >= frames * sizeof(ULONG)) {
                const ULONG *raw = (const ULONG *)prop->value;
                for (UINT f = 0; f < frames; f++) {
                    UINT ms = (UINT)(raw[f] * 10u);
                    slot->delays_ms[f] = (ms < 40u) ? 80u : ms;
                }
            }
            g_free(prop);
        }
        for (UINT f = 0; f < frames; f++) {
            if (!slot->delays_ms[f]) slot->delays_ms[f] = 80u;
        }
        slot->next_tick = GetTickCount() + slot->delays_ms[0];
    }
}

static void overlay_sync_anim_timer(void) {
    BOOL need_anim = FALSE;
    for (DWORD i = 0; i < s_overlay.count; i++) {
        if (s_overlay.gifs[i].is_gif && s_overlay.gifs[i].image &&
            s_overlay.gifs[i].frame_count > 1) {
            need_anim = TRUE;
            break;
        }
    }
    if (need_anim && !s_overlay.anim_timer_on && s_overlay.hwnd) {
        SetTimer(s_overlay.hwnd, IDT_OVERLAY_GIF_ANIM, 60, NULL);
        s_overlay.anim_timer_on = TRUE;
    } else if (!need_anim && s_overlay.anim_timer_on) {
        overlay_stop_anim_timer();
    }
}

/* Misplaced caret is invisible from the outside, so leave a short trail in
 * %APPDATA%\gotv\suggest.log. Enough to tell a bad rect arriving from
 * the text service apart from bad placement done here. Bounded size. */
static void overlay_log(const gchar *fmt, ...) {
    gchar *dir = gtv_user_path(g_get_user_config_dir(), NULL);
    g_mkdir_with_parents(dir, 0755);
    gchar *path = g_build_filename(dir, "suggest.log", NULL);
    g_free(dir);

    FILE *probe = g_fopen(path, "r");
    if (probe) {
        fseek(probe, 0, SEEK_END);
        if (ftell(probe) > 65536) {
            fclose(probe);
            g_remove(path);
            probe = NULL;
        } else fclose(probe);
    }

    FILE *f = g_fopen(path, "a");
    g_free(path);
    if (!f) return;
    GDateTime *now = g_date_time_new_now_local();
    gchar *ts = now ? g_date_time_format(now, "%Y-%m-%d %H:%M:%S") : g_strdup("?");
    fprintf(f, "[%s] ", ts);
    va_list args;
    va_start(args, fmt);
    vfprintf(f, fmt, args);
    va_end(args);
    fputc('\n', f);
    fclose(f);
    g_free(ts);
    if (now) g_date_time_unref(now);
}

/* Real DPI of the monitor the caret is on (shared loader in win_ui.c). */
static UINT overlay_dpi(void) {
    return gtv_ui_dpi(GetForegroundWindow());
}

static HFONT overlay_font(UINT dpi) {
    if (s_overlay.font && s_overlay.font_dpi == dpi)
        return s_overlay.font;
    if (s_overlay.font) {
        DeleteObject(s_overlay.font);
        s_overlay.font = NULL;
        s_overlay.font_dpi = 0;
    }
    s_overlay.font = CreateFontW(-MulDiv(9, dpi, 72), 0, 0, 0, FW_NORMAL,
                                 FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                                 OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                 DEFAULT_QUALITY, DEFAULT_PITCH | FF_DONTCARE,
                                 L"Segoe UI");
    s_overlay.font_dpi = s_overlay.font ? dpi : 0;
    return s_overlay.font;
}

static int overlay_row_height(HDC dc) {
    if (s_overlay.has_gif)
        return MulDiv(52, (int)s_overlay.dpi, 96);
    TEXTMETRICW metrics;
    HFONT font = overlay_font(s_overlay.dpi);
    HFONT old = font ? (HFONT)SelectObject(dc, font) : NULL;
    int pad = MulDiv(10, (int)s_overlay.dpi, 96);
    int height = GetTextMetricsW(dc, &metrics) ? metrics.tmHeight + pad : MulDiv(26, (int)s_overlay.dpi, 96);
    if (old) SelectObject(dc, old);
    return height;
}

static void overlay_measure(int *width, int *height) {
    HDC dc = GetDC(s_overlay.hwnd);
    int min_px = s_overlay.has_gif ? 216 : 140;
    int max_width = MulDiv(min_px, (int)s_overlay.dpi, 96);
    int row_height = MulDiv(s_overlay.has_gif ? 52 : 24, (int)s_overlay.dpi, 96);
    if (dc) {
        row_height = overlay_row_height(dc);
        HFONT font = overlay_font(s_overlay.dpi);
        HFONT old = font ? (HFONT)SelectObject(dc, font) : NULL;
        for (DWORD i = 0; i < s_overlay.count; i++) {
            const WCHAR *txt = s_overlay.gifs[i].is_gif
                ? s_overlay.gifs[i].label : s_overlay.candidates[i];
            int extra = s_overlay.gifs[i].is_gif
                ? MulDiv(92, (int)s_overlay.dpi, 96)
                : MulDiv(36, (int)s_overlay.dpi, 96);
            SIZE size;
            if (GetTextExtentPoint32W(dc, txt, (int)wcslen(txt), &size) &&
                size.cx + extra > max_width)
                max_width = size.cx + extra;
        }
        if (old) SelectObject(dc, old);
        ReleaseDC(s_overlay.hwnd, dc);
    }
    int max_px = MulDiv(340, (int)s_overlay.dpi, 96);
    *width = max_width > max_px ? max_px : max_width;
    *height = (int)s_overlay.count * row_height + MulDiv(6, (int)s_overlay.dpi, 96);
}

/* Position every show, not only the anomalies. A popup that is inside the
     * focused window can still be visually wrong, and logging only failures
     * hid exactly that case for three releases. Throttled to one line per
     * second: this runs on the tray UI thread once per keystroke. */
static void overlay_log_show(DWORD caret_source, RECT caret, RECT fr,
                             int x, int y, int width, int height) {
    static DWORD last = 0;
    DWORD now = GetTickCount();
    if (last && now - last < 1000) return;
    last = now;
    const char *names[] = { "none", "selection", "composition", "win32", "cached" };
    const char *src = (caret_source < 5) ? names[caret_source] : "?";
    overlay_log("show src=%s caret=%ld,%ld,%ld,%ld focus=%ld,%ld,%ld,%ld "
                "popup=%d,%d %dx%d dpi=%u",
                src,
                (long)caret.left, (long)caret.top,
                (long)caret.right, (long)caret.bottom,
                (long)fr.left, (long)fr.top,
                (long)fr.right, (long)fr.bottom, x, y, width, height,
                (unsigned)s_overlay.dpi);
}

static void overlay_show(RECT caret, DWORD caret_source) {
    UINT dpi = overlay_dpi();
    if (dpi != s_overlay.dpi) {
        overlay_log("dpi %u -> %u", (unsigned)s_overlay.dpi, (unsigned)dpi);
        s_overlay.dpi = dpi;
    }

    int width, height;
    overlay_measure(&width, &height);

    HMONITOR monitor = MonitorFromRect(&caret, MONITOR_DEFAULTTONEAREST);
    MONITORINFO info;
    info.cbSize = sizeof(info);
    BOOL have_work = FALSE;
    RECT work;
    /* Only clamp when the work area is known. Defaulting it to the caret rect
     * made the clamp below compare the popup against itself, which pinned it
     * to the caret's own top-left corner. */
    if (monitor && GetMonitorInfoW(monitor, &info)) {
        work = info.rcWork;
        have_work = TRUE;
    }

    int x = caret.left;
    int y = caret.bottom + 2;
    if (have_work) {
        /* Flip above the caret, but only when the popup genuinely fits there:
         * clamping to work.top afterwards used to undo the flip and leave the
         * popup far away from the caret. */
        if (y + height > work.bottom) {
            int above = caret.top - height - 2;
            if (above >= work.top)
                y = above;
            else if (work.bottom - height >= work.top)
                y = work.bottom - height;
        }
        if (x + width > work.right) x = work.right - width;
        if (x < work.left) x = work.left;
        if (y < work.top) y = work.top;
        if (y + height > work.bottom) y = work.bottom - height;
    }

    /* Log where the popup went and why. `src` says which probe produced the
     * rect, `focus` is the window the user is actually typing in: together
     * they separate "the host answered with the wrong box" from "we placed it
     * wrong", which is the one distinction a silent popup cannot make. */
    HWND focus = GetForegroundWindow();
    RECT fr;
    if (focus && GetWindowRect(focus, &fr)) {
        overlay_log_show(caret_source, caret, fr, x, y, width, height);

        /* A rect that misses the focused window entirely is produced upstream
         * in the text service -- the clearest sign of a wrong position. */
        RECT probe = caret;
        if (probe.right == probe.left) probe.right = probe.left + 1;
        if (probe.bottom == probe.top) probe.bottom = probe.top + 1;
        RECT hit;
        if (!IntersectRect(&hit, &probe, &fr)) {
            overlay_log("ANOMALY caret outside focus window "
                        "%ld,%ld,%ld,%ld -> popup at %d,%d dpi %u",
                        (long)caret.left, (long)caret.top,
                        (long)caret.right, (long)caret.bottom, x, y,
                        (unsigned)s_overlay.dpi);
        }
    }

    SetWindowPos(s_overlay.hwnd, HWND_TOPMOST, x, y, width, height,
                 SWP_NOACTIVATE | SWP_SHOWWINDOW);
    InvalidateRect(s_overlay.hwnd, NULL, TRUE);
}

static void overlay_paint(HWND hwnd) {
    PAINTSTRUCT ps;
    HDC dc = BeginPaint(hwnd, &ps);
    RECT client;
    GetClientRect(hwnd, &client);
    int cw = client.right, ch = client.bottom;
    GtvUiCanvas cv;
    if (gtv_ui_canvas_begin(&cv, dc, cw, ch)) {
        const GtvUiPalette *pal = gtv_ui_palette();
        UINT dpi = s_overlay.dpi ? s_overlay.dpi : gtv_ui_dpi(hwnd);
        gtv_ui_fill_round_rect(cv.g, 0.0f, 0.0f, (REAL)cw, (REAL)ch,
                               0.0f, pal->card, pal->card_border);

        int row_height = overlay_row_height(cv.mem_dc);
        HFONT font = overlay_font(dpi);
        int gutter = gtv_ui_scale(3, dpi);
        int indent = gtv_ui_scale(8, dpi);
        BOOL use_d2d = overlay_ensure_d2d(dpi);

        /* Pass 1: draw row backgrounds, GIF thumbnail frames, and GDI fallback text. */
        int thumb_box = gtv_ui_scale(44, dpi);
        for (DWORD i = 0; i < s_overlay.count; i++) {
            RECT row = { gutter, gutter + (int)i * row_height, cw - gutter,
                         gutter + ((int)i + 1) * row_height };
            gboolean selected = (i == s_overlay.selected);
            if (selected) {
                gtv_ui_fill_round_rect(cv.g, (REAL)row.left, (REAL)row.top,
                                       (REAL)(row.right - row.left), (REAL)(row.bottom - row.top),
                                       (REAL)gtv_ui_scale(GTV_UI_RADIUS_ROW, dpi),
                                       pal->accent, 0);
            }
            int text_left = row.left + indent;
            if (s_overlay.gifs[i].is_gif) {
                int tx = row.left + gtv_ui_scale(4, dpi);
                int ty = row.top + ((row.bottom - row.top) - thumb_box) / 2;
                gtv_ui_fill_round_rect(cv.g, (REAL)tx, (REAL)ty, (REAL)thumb_box, (REAL)thumb_box,
                                       (REAL)gtv_ui_scale(4, dpi), pal->bg, pal->card_border);
                text_left = tx + thumb_box + indent;
            }
            if (!use_d2d) {
                const WCHAR *txt = s_overlay.gifs[i].is_gif
                    ? s_overlay.gifs[i].label : s_overlay.candidates[i];
                RECT trc = { text_left, row.top, row.right - indent, row.bottom };
                COLORREF tc = selected ? RGB(0xFF, 0xFF, 0xFF) : pal->text_primary;
                gtv_ui_draw_text_w(cv.mem_dc, txt, &trc, tc, font,
                                   DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS);
            }
        }

        /* Flush & release GDI+ Graphics before Direct2D binds cv.mem_dc so D2D
         * never drops or overwrites unflushed GDI+ drawing. */
        if (cv.g) {
            GdipDeleteGraphics(cv.g);
            cv.g = NULL;
        }

        /* Pass 2: draw text and color emoji via Direct2D/DirectWrite without mixing GDI calls. */
        if (use_d2d) {
            RECT full = { 0, 0, cw, ch };
            if (SUCCEEDED(ID2D1DCRenderTarget_BindDC(s_d2dRT, cv.mem_dc, &full))) {
                ID2D1DCRenderTarget_BeginDraw(s_d2dRT);
                for (DWORD i = 0; i < s_overlay.count; i++) {
                    RECT row = { gutter, gutter + (int)i * row_height, cw - gutter,
                                 gutter + ((int)i + 1) * row_height };
                    gboolean selected = (i == s_overlay.selected);
                    COLORREF tc = selected ? RGB(0xFF, 0xFF, 0xFF) : pal->text_primary;
                    D2D1_COLOR_F col = {
                        GetRValue(tc) / 255.0f,
                        GetGValue(tc) / 255.0f,
                        GetBValue(tc) / 255.0f,
                        1.0f
                    };
                    ID2D1SolidColorBrush_SetColor(s_d2dBrush, &col);
                    const WCHAR *txt = s_overlay.gifs[i].is_gif
                        ? s_overlay.gifs[i].label : s_overlay.candidates[i];
                    int text_left = s_overlay.gifs[i].is_gif
                        ? (row.left + gtv_ui_scale(4, dpi) + thumb_box + indent)
                        : (row.left + indent);
                    IDWriteTextFormat *fmt = (!s_overlay.gifs[i].is_gif &&
                                              overlay_is_emoji_candidate(txt))
                        ? s_dwEmojiFmt : s_dwTextFmt;
                    D2D1_RECT_F dr = {
                        (FLOAT)text_left, (FLOAT)row.top,
                        (FLOAT)(row.right - indent), (FLOAT)row.bottom
                    };
                    ID2D1DCRenderTarget_DrawText(
                        s_d2dRT, txt, (UINT32)wcslen(txt),
                        fmt, &dr, (ID2D1Brush *)s_d2dBrush,
                        D2D1_DRAW_TEXT_OPTIONS_ENABLE_COLOR_FONT | D2D1_DRAW_TEXT_OPTIONS_CLIP,
                        DWRITE_MEASURING_MODE_NATURAL);

                    if (s_overlay.gifs[i].is_gif) {
                        COLORREF mc = selected ? RGB(0xFF, 0xE4, 0xE6) : pal->text_muted;
                        D2D1_COLOR_F mcol = {
                            GetRValue(mc) / 255.0f,
                            GetGValue(mc) / 255.0f,
                            GetBValue(mc) / 255.0f,
                            1.0f
                        };
                        ID2D1SolidColorBrush_SetColor(s_d2dBrush, &mcol);
                        int badge_w = gtv_ui_scale(28, dpi);
                        D2D1_RECT_F br = {
                            (FLOAT)(row.right - indent - badge_w), (FLOAT)row.top,
                            (FLOAT)(row.right - indent), (FLOAT)row.bottom
                        };
                        ID2D1DCRenderTarget_DrawText(
                            s_d2dRT, L"GIF", 3,
                            s_dwTextFmt, &br, (ID2D1Brush *)s_d2dBrush,
                            D2D1_DRAW_TEXT_OPTIONS_CLIP,
                            DWRITE_MEASURING_MODE_NATURAL);
                    }
                }
                ID2D1DCRenderTarget_EndDraw(s_d2dRT, NULL, NULL);
            }
        }

        /* Pass 3: draw animated GIF frames onto cv.mem_dc AFTER Direct2D EndDraw
         * so Direct2D never clobbers the GDI+ GIF bitmap. */
        if (s_overlay.has_gif) {
            GpGraphics *gif_g = NULL;
            if (GdipCreateFromHDC(cv.mem_dc, &gif_g) == 0 && gif_g) {
                for (DWORD i = 0; i < s_overlay.count; i++) {
                    if (!s_overlay.gifs[i].is_gif) continue;
                    OverlayGifSlot *gs = &s_overlay.gifs[i];
                    if (!gs->image || gs->width == 0 || gs->height == 0) continue;
                    RECT row = { gutter, gutter + (int)i * row_height, cw - gutter,
                                 gutter + ((int)i + 1) * row_height };
                    int tx = row.left + gtv_ui_scale(4, dpi);
                    int ty = row.top + ((row.bottom - row.top) - thumb_box) / 2;
                    int inner = thumb_box - 2;
                    int dw = inner, dh = inner;
                    if (gs->width > gs->height)
                        dh = (int)((UINT64)inner * gs->height / gs->width);
                    else if (gs->height > gs->width)
                        dw = (int)((UINT64)inner * gs->width / gs->height);
                    if (dw < 1) dw = 1;
                    if (dh < 1) dh = 1;
                    int dx = tx + (thumb_box - dw) / 2;
                    int dy = ty + (thumb_box - dh) / 2;
                    GdipDrawImageRectI(gif_g, gs->image, dx, dy, dw, dh);
                }
                GdipDeleteGraphics(gif_g);
            }
        }
        gtv_ui_canvas_end(&cv);
    }
    EndPaint(hwnd, &ps);
}

static void overlay_tick_gif_anim(HWND hwnd) {
    if (!IsWindowVisible(hwnd) || !s_overlay.has_gif) {
        overlay_stop_anim_timer();
        return;
    }
    DWORD now = GetTickCount();
    BOOL changed = FALSE;
    for (DWORD i = 0; i < s_overlay.count; i++) {
        OverlayGifSlot *gs = &s_overlay.gifs[i];
        if (!gs->is_gif || !gs->image || gs->frame_count <= 1 || !gs->delays_ms)
            continue;
        if ((LONG)(now - gs->next_tick) >= 0) {
            gs->frame_index = (gs->frame_index + 1) % gs->frame_count;
            GdipImageSelectActiveFrame(gs->image, &GTV_FrameDimensionTime, gs->frame_index);
            gs->next_tick = now + gs->delays_ms[gs->frame_index];
            changed = TRUE;
        }
    }
    if (changed)
        InvalidateRect(hwnd, NULL, FALSE);
}

static LRESULT CALLBACK overlay_wndproc(HWND hwnd, UINT message,
                                        WPARAM wparam, LPARAM lparam) {
    switch (message) {
        case WM_ERASEBKGND:
            return 1;
        case WM_GTV_THEME_CHANGED:
            if (IsWindowVisible(hwnd)) InvalidateRect(hwnd, NULL, FALSE);
            return 0;
        case WM_TIMER:
            if (wparam == IDT_OVERLAY_GIF_ANIM) {
                overlay_tick_gif_anim(hwnd);
                return 0;
            }
            if (wparam == IDT_OVERLAY_GIF_PASTE) {
                KillTimer(hwnd, IDT_OVERLAY_GIF_PASTE);
                INPUT inp[4];
                memset(inp, 0, sizeof(inp));
                inp[0].type = INPUT_KEYBOARD;
                inp[0].ki.wVk = VK_CONTROL;
                inp[1].type = INPUT_KEYBOARD;
                inp[1].ki.wVk = 'V';
                inp[2].type = INPUT_KEYBOARD;
                inp[2].ki.wVk = 'V';
                inp[2].ki.dwFlags = KEYEVENTF_KEYUP;
                inp[3].type = INPUT_KEYBOARD;
                inp[3].ki.wVk = VK_CONTROL;
                inp[3].ki.dwFlags = KEYEVENTF_KEYUP;
                SendInput(4, inp, sizeof(INPUT));
                return 0;
            }
            break;
        case WM_PAINT:
            overlay_paint(hwnd);
            return 0;
        case WM_MOUSEACTIVATE:
            return MA_NOACTIVATE;
        case WM_NCHITTEST:
            return HTTRANSPARENT;
        default:
            break;
    }
    return DefWindowProcW(hwnd, message, wparam, lparam);
}

BOOL gtv_suggest_overlay_init(HINSTANCE instance, HWND owner) {
    WNDCLASSW window_class = {0};
    window_class.lpfnWndProc = overlay_wndproc;
    window_class.hInstance = instance;
    window_class.hCursor = LoadCursor(NULL, IDC_ARROW);
    window_class.hbrBackground = NULL;
    window_class.lpszClassName = GTV_SUGGEST_OVERLAY_CLASS;
    if (!RegisterClassW(&window_class) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS)
        return FALSE;

    s_overlay.hwnd = CreateWindowExW(WS_EX_TOPMOST | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW,
                                     GTV_SUGGEST_OVERLAY_CLASS, L"GoTV",
                                     WS_POPUP, 0, 0, 1, 1, owner, NULL, instance, NULL);
    if (s_overlay.hwnd) {
        gtv_ui_gdip_acquire();
        gtv_ui_register_themed_window(s_overlay.hwnd);
        gtv_ui_apply_popup_corner(s_overlay.hwnd);
        s_overlay.dpi = overlay_dpi();
    }
    return s_overlay.hwnd != NULL;
}

void gtv_suggest_overlay_cleanup(void) {
    if (s_overlay.hwnd) {
        overlay_clear_all_gifs();
        gtv_ui_unregister_themed_window(s_overlay.hwnd);
        if (IsWindow(s_overlay.hwnd)) DestroyWindow(s_overlay.hwnd);
        gtv_ui_gdip_release();
    }
    s_overlay.hwnd = NULL;
    overlay_release_d2d();
    if (s_overlay.font) DeleteObject(s_overlay.font);
    s_overlay.font = NULL;
    s_overlay.font_dpi = 0;
    s_overlay.dpi = 0;
    s_overlay.source_pid = 0;
    s_overlay.generation = 0;
    s_overlay.count = 0;
    s_overlay.selected = 0;
}

static BOOL overlay_decode_candidate(const char *input, WCHAR *output) {
    const char *nul = (const char *)memchr(input, '\0', GTV_SUGGEST_IPC_CANDIDATE_BYTES);
    if (!nul || nul == input) return FALSE;
    int bytes = (int)(nul - input) + 1;
    int chars = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, input, bytes,
                                    output, GTV_SUGGEST_IPC_CANDIDATE_BYTES);
    return chars > 0;
}

BOOL gtv_suggest_overlay_handle_copydata(const COPYDATASTRUCT *copydata) {
    if (!s_overlay.hwnd || !copydata || copydata->dwData != GTV_SUGGEST_COPYDATA_ID ||
        copydata->cbData != sizeof(GtvSuggestIpcPayload) || !copydata->lpData)
        return FALSE;

    const GtvSuggestIpcPayload *payload = (const GtvSuggestIpcPayload *)copydata->lpData;
    if (payload->version != GTV_SUGGEST_IPC_VERSION || !payload->source_pid ||
        !payload->generation || payload->candidate_count > GTV_SUGGEST_IPC_MAX_CANDIDATES)
        return FALSE;

    if (payload->command == GTV_SUGGEST_IPC_HIDE) {
        if (payload->candidate_count != 0 || payload->source_pid != s_overlay.source_pid ||
            payload->generation < s_overlay.generation)
            return FALSE;
        s_overlay.generation = payload->generation;
        s_overlay.count = 0;
        overlay_stop_anim_timer();
        ShowWindow(s_overlay.hwnd, SW_HIDE);
        return TRUE;
    }
    if (payload->command != GTV_SUGGEST_IPC_SHOW || payload->candidate_count == 0)
        return FALSE;
    if (payload->source_pid == s_overlay.source_pid &&
        payload->generation < s_overlay.generation)
        return FALSE;

    WCHAR candidates[GTV_SUGGEST_IPC_MAX_CANDIDATES][GTV_SUGGEST_IPC_CANDIDATE_BYTES];
    for (DWORD i = 0; i < payload->candidate_count; i++) {
        if (!overlay_decode_candidate(payload->candidates[i], candidates[i])) return FALSE;
    }

    s_overlay.source_pid = payload->source_pid;
    s_overlay.generation = payload->generation;
    s_overlay.count = payload->candidate_count;
    s_overlay.selected = payload->selected < payload->candidate_count
                         ? payload->selected : 0;
    memcpy(s_overlay.candidates, candidates, sizeof(candidates));

    BOOL any_gif = FALSE;
    for (DWORD i = 0; i < payload->candidate_count; i++) {
        gchar *lbl = NULL, *rpath = NULL;
        if (gtv_gif_parse_candidate(payload->candidates[i], &lbl, &rpath)) {
            overlay_load_gif_slot(&s_overlay.gifs[i], lbl, rpath);
            any_gif = TRUE;
            g_free(lbl);
            g_free(rpath);
        } else {
            overlay_clear_gif_slot(&s_overlay.gifs[i]);
        }
    }
    for (DWORD i = payload->candidate_count; i < GTV_SUGGEST_IPC_MAX_CANDIDATES; i++)
        overlay_clear_gif_slot(&s_overlay.gifs[i]);
    s_overlay.has_gif = any_gif;

    overlay_show(payload->caret_screen, payload->caret_source);
    overlay_sync_anim_timer();
    return TRUE;
}

BOOL gtv_suggest_overlay_handle_gif_paste(const COPYDATASTRUCT *copydata) {
    if (!s_overlay.hwnd || !copydata || copydata->dwData != GTV_GIF_PASTE_COPYDATA_ID ||
        !copydata->lpData || copydata->cbData < 2 || copydata->cbData > 1024)
        return FALSE;
    const char *raw = (const char *)copydata->lpData;
    if (raw[copydata->cbData - 1] != '\0' || !g_utf8_validate(raw, -1, NULL))
        return FALSE;

    gchar *resolved = gtv_gif_resolve_path(raw);
    if (!resolved) return FALSE;
    WCHAR wpath[MAX_PATH] = {0};
    int wlen = MultiByteToWideChar(CP_UTF8, 0, resolved, -1, wpath, MAX_PATH - 1);
    gchar *gif_bytes = NULL;
    gsize gif_len = 0;
    gboolean read_ok = g_file_get_contents(resolved, &gif_bytes, &gif_len, NULL);
    g_free(resolved);
    if (wlen <= 1 || GetFileAttributesW(wpath) == INVALID_FILE_ATTRIBUTES) {
        g_free(gif_bytes);
        return FALSE;
    }

    /* Retry OpenClipboard briefly in case the host app just released it */
    BOOL opened = FALSE;
    for (int attempt = 0; attempt < 5; attempt++) {
        if (OpenClipboard(s_overlay.hwnd)) {
            opened = TRUE;
            break;
        }
        Sleep(10);
    }
    if (!opened) {
        g_free(gif_bytes);
        return FALSE;
    }

    EmptyClipboard();
    BOOL placed = FALSE;

    /* 1. CF_HDROP: file drop pointing to the .gif (preserves full animation in
     *    Zalo, Telegram, Discord, Slack, Teams, browsers, Explorer, Office). */
    SIZE_T drop_bytes = sizeof(DROPFILES) + ((SIZE_T)wlen + 1) * sizeof(WCHAR);
    HGLOBAL hDrop = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, drop_bytes);
    if (hDrop) {
        DROPFILES *df = (DROPFILES *)GlobalLock(hDrop);
        if (df) {
            df->pFiles = sizeof(DROPFILES);
            df->fWide = TRUE;
            memcpy((BYTE *)df + sizeof(DROPFILES), wpath, (SIZE_T)wlen * sizeof(WCHAR));
            GlobalUnlock(hDrop);
            if (SetClipboardData(CF_HDROP, hDrop))
                placed = TRUE;
            else
                GlobalFree(hDrop);
        } else {
            GlobalFree(hDrop);
        }
    }

    /* 2. Registered "GIF" format: raw animated GIF89a stream for rich editors */
    if (read_ok && gif_bytes && gif_len > 0 && gif_len <= 32 * 1024 * 1024) {
        UINT cf_gif = RegisterClipboardFormatW(L"GIF");
        if (cf_gif) {
            HGLOBAL hGif = GlobalAlloc(GMEM_MOVEABLE, gif_len);
            if (hGif) {
                void *dst = GlobalLock(hGif);
                if (dst) {
                    memcpy(dst, gif_bytes, gif_len);
                    GlobalUnlock(hGif);
                    if (SetClipboardData(cf_gif, hGif))
                        placed = TRUE;
                    else
                        GlobalFree(hGif);
                } else {
                    GlobalFree(hGif);
                }
            }
        }
    }
    g_free(gif_bytes);
    CloseClipboard();

    if (placed) {
        overlay_stop_anim_timer();
        ShowWindow(s_overlay.hwnd, SW_HIDE);
        /* Defer Ctrl+V by 50ms via a one-shot timer so WM_COPYDATA returns
         * first and the host app's UI thread unblocks before receiving paste. */
        SetTimer(s_overlay.hwnd, IDT_OVERLAY_GIF_PASTE, 50, NULL);
    }
    return placed;
}
