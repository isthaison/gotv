/* Keyboard (Win+Space) manager window — modern Dark/Light Win32 + GDI+ UI
 * powered by windows/win_ui.{h,c}.
 *
 * Uses two underline tabs in one window:
 *   Tab 0: Current Win+Space keyboard list (reorder up/down, remove, default, save)
 *   Tab 1: Add keyboard picker (language pills + available keyboards list)
 *
 * Reading and writing still run on a GLib worker thread posting WM_KBD_DONE
 * back to the UI thread, so the window stays responsive while PowerShell runs. */
#include "keyboard.h"
#include "input_setup.h"
#include "resource.h"
#include "win_ui.h"
#include "win_utf.h"
#include "engine.h"

#include <windows.h>
#include <wchar.h>
#include <glib.h>

#define WM_KBD_DONE     (WM_APP + 40)
#define TIMER_KBD_TOAST 4201
#define GTV_KBD_MAX_LANGS 64

enum {
    KBD_TAB_CURRENT = 0,
    KBD_TAB_ADD     = 1
};

enum {
    HIT_KBD_NONE = 0,
    HIT_KBD_TAB_CURRENT = 10,
    HIT_KBD_TAB_ADD     = 11,
    HIT_KBD_UP          = 20,
    HIT_KBD_DOWN        = 21,
    HIT_KBD_REMOVE      = 22,
    HIT_KBD_DEFAULT     = 23,
    HIT_KBD_SAVE        = 24,
    HIT_KBD_CLOSE       = 25,
    HIT_KBD_SB_CUR      = 26,
    HIT_KBD_ADD_CONFIRM = 30,
    HIT_KBD_SB_ADD      = 31,
    HIT_KBD_LANG_BASE   = 100,   /* + 0..63 */
    HIT_KBD_ROW_BASE    = 1000,  /* + 0..N */
    HIT_KBD_AVAIL_BASE  = 2000   /* + 0..N */
};

typedef struct {
    HWND        hwnd;
    GtvKbdList *list;
    gboolean    is_save;
    gboolean    ok;
    gchar      *error;
} KbdJob;

typedef struct {
    GtvKbdList     *working;
    gboolean        dirty;
    gboolean        busy;
    int             active_tab;
    int             hover_id;
    GtvUiHit        hits[160];
    GtvUiHitList    hit_list;
    GtvUiScrollList cur_list;
    GtvUiScrollList add_list;
    LANGID          langids[GTV_KBD_MAX_LANGS];
    gchar          *lang_labels[GTV_KBD_MAX_LANGS];
    guint           n_langids;
    int             sel_lang;
    GPtrArray      *choices;     /* GtvKbdChoice* */
    GPtrArray      *avail_idx;   /* indices into choices not yet in working */
    GtvUiToast      toast;
    gchar          *status_text;
} KbdState;

static HWND s_hwndKbd = NULL;

static int ask_yesno(HWND hwnd, const gchar *utf8) {
    gunichar2 *w = g_utf8_to_utf16(utf8 ? utf8 : "", -1, NULL, NULL, NULL);
    gunichar2 *t = g_utf8_to_utf16("GoTV", -1, NULL, NULL, NULL);
    int r = IDCANCEL;
    if (w && t) r = MessageBoxW(hwnd, (LPCWSTR)w, (LPCWSTR)t, MB_YESNO | MB_ICONQUESTION);
    g_free(w);
    g_free(t);
    return r;
}

static int cmp_langid(gconstpointer a, gconstpointer b) {
    LANGID x = *(const LANGID *)a, y = *(const LANGID *)b;
    return (x < y) ? -1 : (x > y) ? 1 : 0;
}

/* --------------------------------------------------------------- workers */
static void job_post(KbdJob *job) {
    PostMessageW(job->hwnd, WM_KBD_DONE, 0, (LPARAM)job);
}

static void job_free(KbdJob *job) {
    if (!job) return;
    gtv_kbd_list_free(job->list);
    g_free(job->error);
    g_free(job);
}

static gpointer worker_read(gpointer data) {
    KbdJob *job = data;
    GError *err = NULL;
    job->ok = gtv_kbd_list_load(job->list, &err);
    if (!job->ok && err) job->error = g_strdup(err->message);
    g_clear_error(&err);
    job_post(job);
    return NULL;
}

static gpointer worker_write(gpointer data) {
    KbdJob *job = data;
    GError *err = NULL;
    job->ok = gtv_kbd_list_apply(job->list, &err);
    if (!job->ok) {
        if (err) job->error = g_strdup(err->message);
    } else {
        GError *reload_err = NULL;
        if (!gtv_kbd_list_load(job->list, &reload_err))
            g_clear_error(&reload_err);
    }
    g_clear_error(&err);
    job_post(job);
    return NULL;
}

static void run_read_job(HWND hwnd) {
    KbdJob *job = g_new0(KbdJob, 1);
    job->hwnd = hwnd;
    job->list = gtv_kbd_list_new();
    GThread *th = g_thread_new("gtv-kbd", worker_read, job);
    if (!th) {
        job_free(job);
        return;
    }
    g_thread_unref(th);
}

/* ------------------------------------------------------- add-tab helpers */
static void kbd_clear_langs(KbdState *st) {
    for (guint i = 0; i < st->n_langids; i++)
        g_clear_pointer(&st->lang_labels[i], g_free);
    st->n_langids = 0;
}

static void kbd_refresh_avail(KbdState *st) {
    g_clear_pointer(&st->choices, gtv_kbd_choices_free);
    if (!st->avail_idx) st->avail_idx = g_ptr_array_new();
    else g_ptr_array_set_size(st->avail_idx, 0);

    if (st->sel_lang < 0 || (guint)st->sel_lang >= st->n_langids) {
        st->add_list.total = 0;
        st->add_list.selected = -1;
        gtv_ui_list_clamp(&st->add_list);
        return;
    }
    LANGID langid = st->langids[st->sel_lang];
    st->choices = gtv_kbd_choices_for_langid(langid);
    if (st->choices) {
        for (guint i = 0; i < st->choices->len; i++) {
            const GtvKbdChoice *c = g_ptr_array_index(st->choices, i);
            if (gtv_kbd_list_has(st->working, c->tip)) continue;
            g_ptr_array_add(st->avail_idx, GUINT_TO_POINTER(i));
        }
    }
    st->add_list.total = (int)st->avail_idx->len;
    if (st->add_list.selected >= st->add_list.total)
        st->add_list.selected = st->add_list.total > 0 ? 0 : -1;
    if (st->add_list.selected < 0 && st->add_list.total > 0)
        st->add_list.selected = 0;
    gtv_ui_list_clamp(&st->add_list);
}

static void kbd_rebuild_langs(KbdState *st) {
    kbd_clear_langs(st);
    const LANGID VI = 0x042a;
    GArray *ids = g_array_new(FALSE, FALSE, sizeof(LANGID));
    gtv_kbd_langids_of(st->working, ids);
    gboolean has_vi = FALSE;
    for (guint i = 0; i < ids->len; i++)
        if (g_array_index(ids, LANGID, i) == VI) has_vi = TRUE;
    if (!has_vi) g_array_append_val(ids, VI);
    g_array_sort(ids, (GCompareFunc)cmp_langid);

    int vi_row = -1;
    for (guint i = 0; i < ids->len && st->n_langids < GTV_KBD_MAX_LANGS; i++) {
        LANGID id = g_array_index(ids, LANGID, i);
        WCHAR name[48] = {0};
        GetLocaleInfoW((LCID)id, LOCALE_SENGLANGUAGE, name, 48);
        if (!name[0]) _snwprintf(name, 48, L"0x%04x", (unsigned)id);
        if (id == VI) {
            wcscat_s(name, 48, L" (GoTV)");
            vi_row = (int)st->n_langids;
        }
        st->langids[st->n_langids] = id;
        st->lang_labels[st->n_langids] = g_utf16_to_utf8((const gunichar2 *)name, -1, NULL, NULL, NULL);
        st->n_langids++;
    }
    g_array_free(ids, TRUE);
    st->sel_lang = (vi_row >= 0) ? vi_row : 0;
    kbd_refresh_avail(st);
}

static void kbd_add_selected(HWND hwnd, KbdState *st) {
    if (!st || st->busy || !st->choices || !st->avail_idx) return;
    if (st->add_list.selected < 0 || (guint)st->add_list.selected >= st->avail_idx->len) return;
    if (st->sel_lang < 0 || (guint)st->sel_lang >= st->n_langids) return;
    guint cidx = GPOINTER_TO_UINT(g_ptr_array_index(st->avail_idx, (guint)st->add_list.selected));
    if (cidx >= st->choices->len) return;
    const GtvKbdChoice *pick = g_ptr_array_index(st->choices, cidx);
    LANGID langid = st->langids[st->sel_lang];
    gchar *lang = gtv_kbd_existing_tag(st->working, langid);
    if (!lang) lang = gtv_kbd_tag_for_langid(langid);
    if (!lang) return;
    gtv_kbd_list_add(st->working, lang, pick->tip);
    g_free(lang);
    st->dirty = TRUE;
    st->cur_list.total = (int)st->working->items->len;
    kbd_refresh_avail(st);
    gtv_ui_toast_show(&st->toast, hwnd, TIMER_KBD_TOAST,
                      gtv_i18n("Đã thêm bàn phím — bấm \"Lưu\" để áp dụng.",
                               "Keyboard added — click \"Save\" to apply."),
                      GTV_UI_TOAST_SUCCESS, 2500);
    InvalidateRect(hwnd, NULL, FALSE);
}

/* --------------------------------------------------------------- actions */
static void kbd_set_status(KbdState *st, const char *msg) {
    g_free(st->status_text);
    st->status_text = msg ? g_strdup(msg) : NULL;
}

static void kbd_start_save(HWND hwnd, KbdState *st) {
    if (!st || st->busy) return;
    if (LOWORD((ULONG_PTR)GetKeyboardLayout(0)) == 0x042a)
        ActivateKeyboardLayout((HKL)(ULONG_PTR)0x04090409, 0);
    KbdJob *job = g_new0(KbdJob, 1);
    job->hwnd = hwnd;
    job->list = gtv_kbd_list_new();
    gtv_kbd_list_copy(job->list, st->working);
    job->is_save = TRUE;
    st->busy = TRUE;
    kbd_set_status(st, gtv_i18n("Đang lưu danh sách bàn phím...", "Saving keyboard list..."));
    InvalidateRect(hwnd, NULL, FALSE);
    GThread *th = g_thread_new("gtv-kbd-save", worker_write, job);
    if (th) g_thread_unref(th);
    else {
        job_free(job);
        st->busy = FALSE;
        kbd_set_status(st, gtv_i18n("Không tạo được luồng lưu.", "Could not create save worker."));
        InvalidateRect(hwnd, NULL, FALSE);
    }
}

static void kbd_on_close(HWND hwnd, KbdState *st) {
    if (st && st->busy) return;
    if (st && st->dirty) {
        if (ask_yesno(hwnd,
                      gtv_i18n("Lưu danh sách bàn phím mới?\n\n"
                               "Chọn \"Có\" để lưu, \"Không\" để bỏ qua.",
                               "Save new keyboard list?\n\n"
                               "Select \"Yes\" to save, \"No\" to discard.")) == IDYES) {
            kbd_start_save(hwnd, st);
            return;
        }
    }
    DestroyWindow(hwnd);
}

/* ----------------------------------------------------------------- paint */
static void paint_kbd_window(HWND hwnd, KbdState *st, HDC out_hdc, int cw, int ch) {
    UINT dpi = gtv_ui_dpi(hwnd);
    GtvUiCanvas cv;
    if (!gtv_ui_canvas_begin(&cv, out_hdc, cw, ch)) return;
    HDC mem = cv.mem_dc;
    GpGraphics *g = cv.g;
    const GtvUiPalette *pal = gtv_ui_palette();

    gtv_ui_hit_reset(&st->hit_list);
    gtv_ui_fill_round_rect(g, 0, 0, (REAL)cw, (REAL)ch, 0, pal->bg, 0);

    HFONT f_tab = gtv_ui_make_font(13, FW_SEMIBOLD, dpi);
    HFONT f_hdr = gtv_ui_make_font(12, FW_SEMIBOLD, dpi);
    HFONT f_txt = gtv_ui_make_font(12, FW_NORMAL, dpi);
    HFONT f_sub = gtv_ui_make_font(11, FW_NORMAL, dpi);
    HFONT f_btn = gtv_ui_make_font(12, FW_MEDIUM, dpi);

    int pad = gtv_ui_scale(16, dpi);
    int gap = gtv_ui_scale(8, dpi);
    int y = gtv_ui_scale(10, dpi);

    /* Top underline tabs */
    const GtvUiTabItem tabs[2] = {
        { .label = gtv_i18n("Danh sách Win+Space", "Win+Space List"), .id = HIT_KBD_TAB_CURRENT, .disabled = st->busy },
        { .label = gtv_i18n("Thêm bàn phím", "Add Keyboard"),         .id = HIT_KBD_TAB_ADD,     .disabled = st->busy },
    };
    RECT tab_rc = { pad, y, pad + gtv_ui_scale(320, dpi), y + gtv_ui_scale(34, dpi) };
    gtv_ui_draw_tabs(g, mem, pal, &st->hit_list, tab_rc, tabs, 2,
                     st->active_tab, st->hover_id, GTV_UI_TABS_UNDERLINE, f_tab, dpi);
    y += gtv_ui_scale(44, dpi);

    int btn_h = gtv_ui_scale(32, dpi);
    int btn_y = ch - pad - btn_h;
    int toast_h = gtv_ui_scale(28, dpi);
    int toast_y = btn_y - toast_h - gtv_ui_scale(6, dpi);

    if (st->active_tab == KBD_TAB_CURRENT) {
        int list_h = toast_y - gtv_ui_scale(8, dpi) - y;
        if (list_h < gtv_ui_scale(120, dpi)) list_h = gtv_ui_scale(120, dpi);
        gtv_ui_draw_card(g, pal, pad, y, cw - pad * 2, list_h, dpi);

        int hdr_h = gtv_ui_scale(30, dpi);
        int col1 = (cw - pad * 2) * 65 / 100;
        RECT h1 = { pad + gtv_ui_scale(14, dpi), y + gtv_ui_scale(4, dpi), pad + col1, y + hdr_h };
        RECT h2 = { pad + col1 + gtv_ui_scale(8, dpi), y + gtv_ui_scale(4, dpi), cw - pad - gtv_ui_scale(14, dpi), y + hdr_h };
        gtv_ui_draw_text_u8(mem, gtv_i18n("Bàn phím", "Keyboard"), &h1, pal->text_secondary, f_hdr, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        gtv_ui_draw_text_u8(mem, gtv_i18n("Ngôn ngữ", "Language"), &h2, pal->text_secondary, f_hdr, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        gtv_ui_fill_round_rect(g, (REAL)(pad + gtv_ui_scale(10, dpi)), (REAL)(y + hdr_h),
                               (REAL)(cw - pad * 2 - gtv_ui_scale(20, dpi)), 1.0f, 0.0f, pal->divider, 0);

        int row_h = gtv_ui_scale(30, dpi);
        int ry = y + hdr_h + gtv_ui_scale(6, dpi);
        int body_h = (y + list_h - gtv_ui_scale(8, dpi)) - ry;
        st->cur_list.visible_rows = body_h > 0 ? (body_h / row_h) : 1;
        st->cur_list.total = st->working ? (int)st->working->items->len : 0;
        gtv_ui_list_clamp(&st->cur_list);

        RECT sb_area = { pad, ry, cw - pad - gtv_ui_scale(4, dpi), ry + st->cur_list.visible_rows * row_h };
        int sb_res = gtv_ui_list_draw_scrollbar(g, pal, &st->cur_list, &st->hit_list,
                                                HIT_KBD_SB_CUR, st->hover_id, sb_area, dpi);

        if (st->cur_list.total == 0) {
            RECT erc = { pad + gtv_ui_scale(14, dpi), ry + gtv_ui_scale(6, dpi), cw - pad - gtv_ui_scale(14, dpi), ry + row_h + gtv_ui_scale(6, dpi) };
            gtv_ui_draw_text_u8(mem, st->busy ? gtv_i18n("Đang đọc danh sách bàn phím...", "Reading keyboard list...")
                                              : gtv_i18n("Không có bàn phím nào.", "No keyboards found."),
                                &erc, pal->text_muted, f_txt, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        } else {
            for (int r = 0; r < st->cur_list.visible_rows && (st->cur_list.scroll_pos + r) < st->cur_list.total; r++) {
                int idx = st->cur_list.scroll_pos + r;
                const GtvKbd *k = &g_array_index(st->working->items, GtvKbd, (guint)idx);
                int row_y = ry + r * row_h;
                int hid = HIT_KBD_ROW_BASE + idx;
                RECT rr = { pad + gtv_ui_scale(8, dpi), row_y, cw - pad - gtv_ui_scale(8, dpi) - sb_res, row_y + row_h };
                gtv_ui_list_draw_row_bg(g, pal, rr, idx == st->cur_list.selected, st->hover_id == hid, dpi);
                gchar *name = gtv_kbd_tip_name(k->tip);
                RECT c1 = { rr.left + gtv_ui_scale(8, dpi), row_y, pad + col1, row_y + row_h };
                RECT c2 = { pad + col1 + gtv_ui_scale(8, dpi), row_y, rr.right - gtv_ui_scale(8, dpi), row_y + row_h };
                gtv_ui_draw_text_u8(mem, name ? name : k->tip, &c1, pal->text_primary, f_txt, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
                gtv_ui_draw_text_u8(mem, k->lang ? k->lang : "", &c2, pal->text_secondary, f_sub, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
                g_free(name);
                gtv_ui_hit_push(&st->hit_list, rr, hid, !st->busy);
            }
        }

        gboolean has_sel = !st->busy && st->cur_list.selected >= 0 && st->cur_list.selected < st->cur_list.total;
        gboolean can_up = has_sel && st->cur_list.selected > 0;
        gboolean can_dn = has_sel && st->cur_list.selected < st->cur_list.total - 1;

        struct { int id; const char *lbl; gboolean primary; gboolean enabled; } btns[6] = {
            { HIT_KBD_UP,      gtv_i18n("Lên", "Up"),           FALSE, can_up },
            { HIT_KBD_DOWN,    gtv_i18n("Xuống", "Down"),       FALSE, can_dn },
            { HIT_KBD_REMOVE,  gtv_i18n("Xóa", "Remove"),       FALSE, has_sel },
            { HIT_KBD_DEFAULT, gtv_i18n("Mặc định", "Default"), FALSE, !st->busy },
            { HIT_KBD_SAVE,    gtv_i18n("Lưu", "Save"),         st->dirty, !st->busy && st->dirty },
            { HIT_KBD_CLOSE,   gtv_i18n("Đóng", "Close"),       FALSE, !st->busy },
        };
        int bw = (cw - pad * 2 - gap * 5) / 6;
        for (int i = 0; i < 6; i++) {
            RECT brc = { pad + i * (bw + gap), btn_y, pad + i * (bw + gap) + bw, btn_y + btn_h };
            gtv_ui_draw_button(g, mem, pal, brc, btns[i].lbl,
                               btns[i].primary, st->hover_id == btns[i].id,
                               btns[i].enabled, f_btn, dpi);
            gtv_ui_hit_push(&st->hit_list, brc, btns[i].id, btns[i].enabled);
        }
    } else {
        /* Tab 1: Add Keyboard */
        RECT llbl = { pad, y, cw - pad, y + gtv_ui_scale(20, dpi) };
        gtv_ui_draw_text_u8(mem, gtv_i18n("Chọn ngôn ngữ:", "Language:"), &llbl, pal->text_secondary, f_sub, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        y += gtv_ui_scale(24, dpi);

        int px = pad;
        int ph = gtv_ui_scale(28, dpi);
        int pgap = gtv_ui_scale(6, dpi);
        for (guint i = 0; i < st->n_langids; i++) {
            const char *lbl = st->lang_labels[i] ? st->lang_labels[i] : "";
            int pw = gtv_ui_scale(116, dpi);
            if (px + pw > cw - pad && px > pad) {
                px = pad;
                y += ph + pgap;
            }
            RECT prc = { px, y, px + pw, y + ph };
            int hid = HIT_KBD_LANG_BASE + (int)i;
            gtv_ui_draw_button(g, mem, pal, prc, lbl, (int)i == st->sel_lang,
                               st->hover_id == hid, !st->busy, f_sub, dpi);
            gtv_ui_hit_push(&st->hit_list, prc, hid, !st->busy);
            px += pw + pgap;
        }
        y += ph + gtv_ui_scale(12, dpi);

        int list_h = toast_y - gtv_ui_scale(8, dpi) - y;
        if (list_h < gtv_ui_scale(100, dpi)) list_h = gtv_ui_scale(100, dpi);
        gtv_ui_draw_card(g, pal, pad, y, cw - pad * 2, list_h, dpi);

        int row_h = gtv_ui_scale(28, dpi);
        int ry = y + gtv_ui_scale(8, dpi);
        int body_h = (y + list_h - gtv_ui_scale(8, dpi)) - ry;
        st->add_list.visible_rows = body_h > 0 ? (body_h / row_h) : 1;
        st->add_list.total = st->avail_idx ? (int)st->avail_idx->len : 0;
        gtv_ui_list_clamp(&st->add_list);

        RECT sb_area = { pad, ry, cw - pad - gtv_ui_scale(4, dpi), ry + st->add_list.visible_rows * row_h };
        int sb_res = gtv_ui_list_draw_scrollbar(g, pal, &st->add_list, &st->hit_list,
                                                HIT_KBD_SB_ADD, st->hover_id, sb_area, dpi);

        if (!st->avail_idx || st->avail_idx->len == 0) {
            RECT erc = { pad + gtv_ui_scale(14, dpi), ry + gtv_ui_scale(4, dpi), cw - pad - gtv_ui_scale(14, dpi), ry + row_h + gtv_ui_scale(4, dpi) };
            gtv_ui_draw_text_u8(mem, gtv_i18n("Tất cả bàn phím của ngôn ngữ này đã có trong danh sách.",
                                              "All keyboards for this language are already in the list."),
                                &erc, pal->text_muted, f_txt, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        } else {
            for (int r = 0; r < st->add_list.visible_rows && (st->add_list.scroll_pos + r) < st->add_list.total; r++) {
                int idx = st->add_list.scroll_pos + r;
                guint cidx = GPOINTER_TO_UINT(g_ptr_array_index(st->avail_idx, (guint)idx));
                const GtvKbdChoice *c = g_ptr_array_index(st->choices, cidx);
                int row_y = ry + r * row_h;
                int hid = HIT_KBD_AVAIL_BASE + idx;
                RECT rr = { pad + gtv_ui_scale(8, dpi), row_y, cw - pad - gtv_ui_scale(8, dpi) - sb_res, row_y + row_h };
                gtv_ui_list_draw_row_bg(g, pal, rr, idx == st->add_list.selected, st->hover_id == hid, dpi);
                RECT trc = { rr.left + gtv_ui_scale(8, dpi), row_y, rr.right - gtv_ui_scale(8, dpi), row_y + row_h };
                gtv_ui_draw_text_u8(mem, c->name ? c->name : c->tip, &trc, pal->text_primary, f_txt,
                                    DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
                gtv_ui_hit_push(&st->hit_list, rr, hid, !st->busy);
            }
        }

        gboolean can_add = !st->busy && st->avail_idx && st->add_list.selected >= 0 &&
                           (guint)st->add_list.selected < st->avail_idx->len;
        int bw = gtv_ui_scale(160, dpi);
        RECT add_rc = { pad, btn_y, pad + bw, btn_y + btn_h };
        gtv_ui_draw_button(g, mem, pal, add_rc, gtv_i18n("Thêm bàn phím", "Add keyboard"),
                           TRUE, st->hover_id == HIT_KBD_ADD_CONFIRM, can_add, f_btn, dpi);
        gtv_ui_hit_push(&st->hit_list, add_rc, HIT_KBD_ADD_CONFIRM, can_add);

        int cw_btn = gtv_ui_scale(96, dpi);
        RECT cls_rc = { cw - pad - cw_btn, btn_y, cw - pad, btn_y + btn_h };
        gtv_ui_draw_button(g, mem, pal, cls_rc, gtv_i18n("Đóng", "Close"),
                           FALSE, st->hover_id == HIT_KBD_CLOSE, !st->busy, f_btn, dpi);
        gtv_ui_hit_push(&st->hit_list, cls_rc, HIT_KBD_CLOSE, !st->busy);
    }

    /* Toast or persistent status line */
    RECT toast_rc = { pad, toast_y, cw - pad, toast_y + toast_h };
    if (st->toast.visible) {
        gtv_ui_draw_toast(g, mem, pal, &st->toast, toast_rc, f_sub, dpi);
    } else if (st->status_text && *st->status_text) {
        gtv_ui_draw_text_u8(mem, st->status_text, &toast_rc, pal->text_secondary, f_sub,
                            DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
    }

    DeleteObject(f_tab);
    DeleteObject(f_hdr);
    DeleteObject(f_txt);
    DeleteObject(f_sub);
    DeleteObject(f_btn);
    gtv_ui_canvas_end(&cv);
}

/* --------------------------------------------------------------- wndproc */
static LRESULT CALLBACK KbdWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    KbdState *st = (KbdState *)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    switch (msg) {
        case WM_CREATE: {
            gtv_ui_gdip_acquire();
            gtv_ui_register_themed_window(hwnd);
            gtv_ui_apply_dwm_frame(hwnd, FALSE);

            st = g_new0(KbdState, 1);
            st->working = gtv_kbd_list_new();
            gtv_ui_hit_init(&st->hit_list, st->hits, (int)G_N_ELEMENTS(st->hits));
            gtv_ui_list_reset(&st->cur_list);
            gtv_ui_list_reset(&st->add_list);
            st->busy = TRUE;
            kbd_set_status(st, gtv_i18n("Đang đọc danh sách bàn phím...", "Reading keyboard list..."));
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)st);
            run_read_job(hwnd);
            return 0;
        }
        case WM_GTV_THEME_CHANGED:
            gtv_ui_apply_dwm_frame(hwnd, FALSE);
            InvalidateRect(hwnd, NULL, TRUE);
            return 0;
        case WM_TIMER:
            if (st && wParam == TIMER_KBD_TOAST) {
                gtv_ui_toast_tick(&st->toast, hwnd, TIMER_KBD_TOAST);
                return 0;
            }
            break;
        case WM_ERASEBKGND:
            return 1;
        case WM_SIZE:
            InvalidateRect(hwnd, NULL, FALSE);
            return 0;
        case WM_GETMINMAXINFO: {
            MINMAXINFO *mmi = (MINMAXINFO *)lParam;
            UINT dpi = gtv_ui_dpi(hwnd);
            RECT r = { 0, 0, gtv_ui_scale(520, dpi), gtv_ui_scale(400, dpi) };
            AdjustWindowRectEx(&r, WS_OVERLAPPEDWINDOW, FALSE, 0);
            mmi->ptMinTrackSize.x = r.right - r.left;
            mmi->ptMinTrackSize.y = r.bottom - r.top;
            return 0;
        }
        case WM_PAINT: {
            PAINTSTRUCT ps;
            HDC hdc = BeginPaint(hwnd, &ps);
            RECT cr;
            GetClientRect(hwnd, &cr);
            if (st && cr.right > 0 && cr.bottom > 0)
                paint_kbd_window(hwnd, st, hdc, cr.right, cr.bottom);
            EndPaint(hwnd, &ps);
            return 0;
        }
        case WM_LBUTTONDOWN:
            if (st) {
                POINT pt = { (short)LOWORD(lParam), (short)HIWORD(lParam) };
                GtvUiScrollList *ls = (st->active_tab == KBD_TAB_CURRENT) ? &st->cur_list : &st->add_list;
                if (gtv_ui_list_sb_down(ls, hwnd, pt)) {
                    InvalidateRect(hwnd, NULL, FALSE);
                    return 0;
                }
            }
            break;
        case WM_MOUSEMOVE:
            if (st) {
                TRACKMOUSEEVENT tme = { sizeof(tme), TME_LEAVE, hwnd, 0 };
                TrackMouseEvent(&tme);
                POINT pt = { (short)LOWORD(lParam), (short)HIWORD(lParam) };
                GtvUiScrollList *ls = (st->active_tab == KBD_TAB_CURRENT) ? &st->cur_list : &st->add_list;
                if (gtv_ui_list_sb_move(ls, pt)) {
                    InvalidateRect(hwnd, NULL, FALSE);
                    return 0;
                }
                int hid = gtv_ui_hit_find(&st->hit_list, pt, HIT_KBD_NONE);
                if (hid != st->hover_id) {
                    st->hover_id = hid;
                    InvalidateRect(hwnd, NULL, FALSE);
                }
                SetCursor(LoadCursorW(NULL, (LPCWSTR)(hid != HIT_KBD_NONE ? IDC_HAND : IDC_ARROW)));
                return 0;
            }
            break;
        case WM_MOUSELEAVE:
            if (st && st->hover_id != HIT_KBD_NONE) {
                st->hover_id = HIT_KBD_NONE;
                InvalidateRect(hwnd, NULL, FALSE);
            }
            return 0;
        case WM_MOUSEWHEEL:
            if (st) {
                GtvUiScrollList *ls = (st->active_tab == KBD_TAB_CURRENT) ? &st->cur_list : &st->add_list;
                if (gtv_ui_list_wheel(ls, GET_WHEEL_DELTA_WPARAM(wParam), 40))
                    InvalidateRect(hwnd, NULL, FALSE);
                return 0;
            }
            break;
        case WM_LBUTTONDBLCLK:
            if (st && st->active_tab == KBD_TAB_ADD && !st->busy) {
                POINT pt = { (short)LOWORD(lParam), (short)HIWORD(lParam) };
                int hid = gtv_ui_hit_find(&st->hit_list, pt, HIT_KBD_NONE);
                if (hid >= HIT_KBD_AVAIL_BASE) {
                    st->add_list.selected = hid - HIT_KBD_AVAIL_BASE;
                    kbd_add_selected(hwnd, st);
                }
                return 0;
            }
            break;
        case WM_LBUTTONUP:
            if (st) {
                GtvUiScrollList *ls = (st->active_tab == KBD_TAB_CURRENT) ? &st->cur_list : &st->add_list;
                if (gtv_ui_list_sb_up(ls)) return 0;
                POINT pt = { (short)LOWORD(lParam), (short)HIWORD(lParam) };
                int hid = gtv_ui_hit_find(&st->hit_list, pt, HIT_KBD_NONE);
                if (hid == HIT_KBD_TAB_CURRENT || hid == HIT_KBD_TAB_ADD) {
                    int next = (hid == HIT_KBD_TAB_ADD) ? KBD_TAB_ADD : KBD_TAB_CURRENT;
                    if (next != st->active_tab) {
                        st->active_tab = next;
                        if (next == KBD_TAB_ADD) kbd_rebuild_langs(st);
                        InvalidateRect(hwnd, NULL, FALSE);
                    }
                } else if (hid >= HIT_KBD_AVAIL_BASE) {
                    st->add_list.selected = hid - HIT_KBD_AVAIL_BASE;
                    InvalidateRect(hwnd, NULL, FALSE);
                } else if (hid >= HIT_KBD_ROW_BASE) {
                    st->cur_list.selected = hid - HIT_KBD_ROW_BASE;
                    InvalidateRect(hwnd, NULL, FALSE);
                } else if (hid >= HIT_KBD_LANG_BASE && hid < HIT_KBD_LANG_BASE + GTV_KBD_MAX_LANGS) {
                    st->sel_lang = hid - HIT_KBD_LANG_BASE;
                    kbd_refresh_avail(st);
                    InvalidateRect(hwnd, NULL, FALSE);
                } else if (hid == HIT_KBD_UP || hid == HIT_KBD_DOWN) {
                    int sel = st->cur_list.selected;
                    int delta = (hid == HIT_KBD_UP) ? -1 : 1;
                    int target = sel + delta;
                    if (sel >= 0 && target >= 0 && target < (int)st->working->items->len) {
                        gtv_kbd_list_move(st->working, (guint)sel, (guint)target);
                        st->cur_list.selected = target;
                        st->dirty = TRUE;
                        gtv_ui_list_ensure_visible(&st->cur_list, target);
                        InvalidateRect(hwnd, NULL, FALSE);
                    }
                } else if (hid == HIT_KBD_REMOVE) {
                    int sel = st->cur_list.selected;
                    if (sel >= 0 && (guint)sel < st->working->items->len) {
                        if (st->working->items->len <= 1) {
                            gtv_ui_toast_show(&st->toast, hwnd, TIMER_KBD_TOAST,
                                              gtv_i18n("Cần ít nhất một bàn phím trong Windows.",
                                                       "At least one keyboard is required."),
                                              GTV_UI_TOAST_WARNING, 2600);
                        } else {
                            g_array_remove_index(st->working->items, (guint)sel);
                            st->dirty = TRUE;
                            if (st->cur_list.selected >= (int)st->working->items->len)
                                st->cur_list.selected = (int)st->working->items->len - 1;
                            InvalidateRect(hwnd, NULL, FALSE);
                        }
                    }
                } else if (hid == HIT_KBD_DEFAULT) {
                    if (ask_yesno(hwnd,
                                  gtv_i18n("Khôi phục mặc định của GoTV?\n\n"
                                           "Anh (US) + Tiếng Việt (GoTV).\n"
                                           "Các bàn phím khác bạn đã thêm sẽ bị gỡ.",
                                           "Restore GoTV defaults?\n\n"
                                           "English (US) + Vietnamese (GoTV).\n"
                                           "Other keyboards you added will be removed.")) == IDYES) {
                        gtv_kbd_list_set_default(st->working);
                        st->dirty = TRUE;
                        st->cur_list.selected = st->working->items->len > 0 ? 0 : -1;
                        gtv_ui_toast_show(&st->toast, hwnd, TIMER_KBD_TOAST,
                                          gtv_i18n("Đã đưa về mặc định — bấm \"Lưu\" để áp dụng.",
                                                   "Restored to defaults — click \"Save\" to apply."),
                                          GTV_UI_TOAST_INFO, 2600);
                        InvalidateRect(hwnd, NULL, FALSE);
                    }
                } else if (hid == HIT_KBD_SAVE) {
                    kbd_start_save(hwnd, st);
                } else if (hid == HIT_KBD_ADD_CONFIRM) {
                    kbd_add_selected(hwnd, st);
                } else if (hid == HIT_KBD_CLOSE) {
                    kbd_on_close(hwnd, st);
                }
                return 0;
            }
            break;
        case WM_KBD_DONE: {
            KbdJob *job = (KbdJob *)lParam;
            if (st && job && job->is_save) {
                st->busy = FALSE;
                if (job->ok) {
                    gtv_kbd_mark_custom();
                    gtv_input_setup_mark_done();
                    gtv_kbd_list_copy(st->working, job->list);
                    st->dirty = FALSE;
                    kbd_set_status(st, NULL);
                    gtv_ui_toast_show(&st->toast, hwnd, TIMER_KBD_TOAST,
                                      gtv_i18n("Đã lưu danh sách bàn phím.", "Keyboard list saved."),
                                      GTV_UI_TOAST_SUCCESS, 2500);
                } else {
                    const char *err = job->error ? job->error
                                                 : gtv_i18n("Không áp dụng được danh sách bàn phím.", "Could not apply keyboard list.");
                    kbd_set_status(st, err);
                    gtv_ui_toast_show(&st->toast, hwnd, TIMER_KBD_TOAST, err, GTV_UI_TOAST_ERROR, 3500);
                }
                InvalidateRect(hwnd, NULL, FALSE);
                job_free(job);
                return 0;
            }
            if (st && job) {
                st->busy = FALSE;
                if (job->ok) {
                    gtv_kbd_list_copy(st->working, job->list);
                    st->dirty = FALSE;
                    st->cur_list.selected = st->working->items->len > 0 ? 0 : -1;
                    kbd_set_status(st, NULL);
                } else {
                    const char *err = job->error ? job->error
                                                 : gtv_i18n("Không đọc được danh sách bàn phím.", "Could not read keyboard list.");
                    kbd_set_status(st, err);
                    gtv_ui_toast_show(&st->toast, hwnd, TIMER_KBD_TOAST, err, GTV_UI_TOAST_ERROR, 3500);
                }
                InvalidateRect(hwnd, NULL, FALSE);
            }
            job_free(job);
            return 0;
        }
        case WM_KEYDOWN:
            if (wParam == VK_ESCAPE) {
                kbd_on_close(hwnd, st);
                return 0;
            }
            break;
        case WM_CLOSE:
            kbd_on_close(hwnd, st);
            return 0;
        case WM_DESTROY:
            s_hwndKbd = NULL;
            gtv_ui_unregister_themed_window(hwnd);
            if (st) {
                gtv_ui_toast_clear(&st->toast, hwnd, TIMER_KBD_TOAST);
                kbd_clear_langs(st);
                g_clear_pointer(&st->choices, gtv_kbd_choices_free);
                g_clear_pointer(&st->avail_idx, g_ptr_array_unref);
                g_free(st->status_text);
                gtv_kbd_list_free(st->working);
                g_free(st);
                SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
            }
            gtv_ui_gdip_release();
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

void gtv_keyboard_show(HWND parent) {
    (void)parent;
    if (s_hwndKbd && IsWindow(s_hwndKbd)) {
        if (IsIconic(s_hwndKbd)) ShowWindow(s_hwndKbd, SW_RESTORE);
        SetForegroundWindow(s_hwndKbd);
        return;
    }
    HINSTANCE hinst = GetModuleHandleW(NULL);
    WNDCLASSEXW wc = {0};
    wc.cbSize = sizeof(wc);
    wc.style = CS_DBLCLKS;
    wc.lpfnWndProc = KbdWndProc;
    wc.hInstance = hinst;
    wc.hIcon = LoadIconW(hinst, MAKEINTRESOURCEW(IDI_APP_ICON));
    wc.hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
    wc.lpszClassName = L"GoTVKeyboardWindow";
    RegisterClassExW(&wc);

    UINT dpi = gtv_ui_dpi(NULL);
    int w = gtv_ui_scale(580, dpi), h = gtv_ui_scale(460, dpi);
    int x = 0, y = 0;
    gtv_ui_center_rect(w, h, &x, &y);
    RECT wr = { 0, 0, w, h };
    AdjustWindowRectEx(&wr, WS_OVERLAPPEDWINDOW, FALSE, 0);

    gunichar2 *wtitle = g_utf8_to_utf16(gtv_i18n("GoTV — Bàn phím", "GoTV — Keyboards"), -1, NULL, NULL, NULL);
    s_hwndKbd = CreateWindowExW(0, L"GoTVKeyboardWindow", (LPCWSTR)(wtitle ? wtitle : L"GoTV"),
                                WS_OVERLAPPEDWINDOW, x, y, wr.right - wr.left, wr.bottom - wr.top,
                                NULL, NULL, hinst, NULL);
    g_free(wtitle);
    if (s_hwndKbd) {
        ShowWindow(s_hwndKbd, SW_SHOW);
        SetForegroundWindow(s_hwndKbd);
        UpdateWindow(s_hwndKbd);
    }
}
