#include "data.h"
#include "../../engine/internal.h"
#include <gtk/gtk.h>
#include <glib/gstdio.h>
#include <stdlib.h>

enum {
    DATA_TAB_MACRO = 0,
    DATA_TAB_EMOJI = 1,
    DATA_TAB_GIF   = 2
};

typedef struct {
    GtkWidget *dlg;
    GtkWidget *rb_macro;
    GtkWidget *rb_emoji;
    GtkWidget *rb_gif;
    GtkWidget *view;
    GtkListStore *store;
    GtkTreeViewColumn *val_col;
    GtkCellRenderer *val_text_rend;
    GtkCellRenderer *val_pixbuf_rend;
    GtkWidget *val_label;
    GtkWidget *key_entry;
    GtkWidget *val_entry;
    GtkWidget *b_pick_gif;
    GtkWidget *b_dl_gif;
    GtkWidget *gif_preview;
    GtkWidget *note;
    int tab;
    gboolean dirty;
    gboolean dl_busy;
} DataUi;

void data_restart_fcitx5_if_active(void) {
    gchar *binary = g_find_program_in_path("fcitx5-remote");
    if (!binary) return;
    g_free(binary);

    gchar *current = NULL;
    gint status = 0;
    GError *error = NULL;
    if (!g_spawn_command_line_sync("fcitx5-remote -n", &current, NULL,
                                   &status, &error)) {
        g_warning("Could not query Fcitx5: %s", error->message);
        g_clear_error(&error);
        g_free(current);
        return;
    }
    if (status == 0 && current && *g_strstrip(current)) {
        if (!g_spawn_command_line_async("fcitx5-remote -r", &error)) {
            g_warning("Could not restart Fcitx5: %s", error->message);
            g_clear_error(&error);
        }
    }
    g_free(current);
}

static guint data_tab_count(const DataUi *u) {
    if (u->tab == DATA_TAB_GIF) return gtv_gif_count();
    return gtv_table_count(u->tab == DATA_TAB_EMOJI);
}

static gboolean data_tab_get(const DataUi *u, guint i, const gchar **k, const gchar **v) {
    if (u->tab == DATA_TAB_GIF) return gtv_gif_get(i, k, v);
    return gtv_table_get(u->tab == DATA_TAB_EMOJI, i, k, v);
}

static void update_gif_preview(DataUi *u, const gchar *val) {
    if (!u->gif_preview) return;
    if (u->tab != DATA_TAB_GIF || !val || !*val) {
        gtk_image_clear(GTK_IMAGE(u->gif_preview));
        return;
    }
    gchar *resolved = gtv_gif_resolve_path(val);
    if (resolved && g_file_test(resolved, G_FILE_TEST_IS_REGULAR)) {
        GdkPixbuf *pb = gdk_pixbuf_new_from_file_at_scale(resolved, 64, 64, TRUE, NULL);
        if (pb) {
            gtk_image_set_from_pixbuf(GTK_IMAGE(u->gif_preview), pb);
            g_object_unref(pb);
            g_free(resolved);
            return;
        }
    }
    g_free(resolved);
    gtk_image_clear(GTK_IMAGE(u->gif_preview));
}

static void data_refresh(DataUi *u) {
    gtk_list_store_clear(u->store);
    guint n = data_tab_count(u);
    gboolean is_gif = (u->tab == DATA_TAB_GIF);
    for (guint i = 0; i < n; i++) {
        const gchar *k = NULL, *v = NULL;
        if (!data_tab_get(u, i, &k, &v)) continue;
        GdkPixbuf *pb = NULL;
        if (is_gif && v && *v) {
            gchar *resolved = gtv_gif_resolve_path(v);
            if (resolved && g_file_test(resolved, G_FILE_TEST_IS_REGULAR)) {
                pb = gdk_pixbuf_new_from_file_at_scale(resolved, 32, 32, TRUE, NULL);
            }
            g_free(resolved);
        }
        GtkTreeIter it;
        gtk_list_store_append(u->store, &it);
        gtk_list_store_set(u->store, &it, 0, k ? k : "", 1, v ? v : "", 2, pb, -1);
        if (pb) g_object_unref(pb);
    }
}

static gint data_selected(DataUi *u) {
    GtkTreeSelection *sel = gtk_tree_view_get_selection(GTK_TREE_VIEW(u->view));
    GtkTreeModel *model = NULL;
    GtkTreeIter it;
    if (!gtk_tree_selection_get_selected(sel, &model, &it)) return -1;
    GtkTreePath *path = gtk_tree_model_get_path(model, &it);
    gint *idx = path ? gtk_tree_path_get_indices(path) : NULL;
    gint row = idx ? idx[0] : -1;
    if (path) gtk_tree_path_free(path);
    return row;
}

static void data_error(DataUi *u, const char *msg) {
    GtkWidget *d = gtk_message_dialog_new(GTK_WINDOW(u->dlg), GTK_DIALOG_MODAL,
        GTK_MESSAGE_WARNING, GTK_BUTTONS_OK, "%s", msg);
    gtk_dialog_run(GTK_DIALOG(d));
    gtk_widget_destroy(d);
}

static void data_restart_engines_if_active(void) {
    gchar *ibus = g_find_program_in_path("ibus");
    if (ibus) {
        int status = system("ibus restart 2>/dev/null &");
        if (status != 0) g_warning("ibus restart failed (status %d)", status);
        g_free(ibus);
    }
    data_restart_fcitx5_if_active();
}

static gboolean data_persist(DataUi *u) {
    GError *err = NULL;
    gboolean ok = (u->tab == DATA_TAB_GIF)
        ? gtv_gif_save(&err)
        : gtv_table_save(u->tab == DATA_TAB_EMOJI, &err);
    if (!ok) {
        data_error(u, err ? err->message : gtv_i18n("Không lưu được file dữ liệu.", "Could not save data file."));
        g_clear_error(&err);
        return FALSE;
    }
    gtv_tables_reload();
    u->dirty = TRUE;
    data_restart_engines_if_active();
    return TRUE;
}

static void sync_tab_ui(DataUi *u) {
    gboolean is_gif = (u->tab == DATA_TAB_GIF);
    if (u->val_col)
        gtk_tree_view_column_set_title(u->val_col,
            is_gif ? gtv_i18n("Ảnh GIF", "GIF file") : gtv_i18n("Nội dung", "Expansion"));
    if (u->val_text_rend)
        g_object_set(u->val_text_rend, "visible", !is_gif, NULL);
    if (u->val_pixbuf_rend)
        g_object_set(u->val_pixbuf_rend, "visible", is_gif, NULL);
    if (u->val_label)
        gtk_label_set_text(GTK_LABEL(u->val_label),
            is_gif ? gtv_i18n("File GIF:", "GIF file:") : gtv_i18n("Nội dung:", "Expansion:"));
    if (u->b_pick_gif)
        gtk_widget_set_visible(u->b_pick_gif, is_gif);
    if (u->b_dl_gif)
        gtk_widget_set_visible(u->b_dl_gif, is_gif);
    if (u->gif_preview)
        gtk_widget_set_visible(u->gif_preview, is_gif);
    if (u->note) {
        gtk_label_set_text(GTK_LABEL(u->note), is_gif
            ? gtv_i18n("Gõ ::tên (vd ::lgtm, ::shipit) rồi nhấn Tab để dán ảnh GIF. Bấm \"Thêm GIF...\" hoặc thả file .gif vào thư mục gifs/.",
                       "Type ::name (e.g. ::lgtm, ::shipit) and press Tab to paste a GIF. Click \"Add GIF...\" or drop .gif files into gifs/.")
            : gtv_i18n("Thay đổi lưu vào file riêng của bạn. Đóng cửa sổ này sẽ restart IBus/Fcitx5 đang hoạt động để nạp bảng mới.",
                       "Changes are saved to your personal file. Closing this window restarts active IBus/Fcitx5 engines to load the new table."));
    }
    update_gif_preview(u, NULL);
}

static void on_type_toggled(GtkWidget *w, gpointer data) {
    DataUi *u = data;
    if (!gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(w))) return;
    if (w == u->rb_gif) u->tab = DATA_TAB_GIF;
    else if (w == u->rb_emoji) u->tab = DATA_TAB_EMOJI;
    else u->tab = DATA_TAB_MACRO;
    gtk_entry_set_text(GTK_ENTRY(u->key_entry), "");
    gtk_entry_set_text(GTK_ENTRY(u->val_entry), "");
    sync_tab_ui(u);
    data_refresh(u);
}

static void on_selection_changed(GtkTreeSelection *sel, gpointer data) {
    DataUi *u = data;
    GtkTreeModel *model = NULL;
    GtkTreeIter it;
    if (!gtk_tree_selection_get_selected(sel, &model, &it)) return;
    GtkTreePath *path = gtk_tree_model_get_path(model, &it);
    gint *idx = path ? gtk_tree_path_get_indices(path) : NULL;
    if (idx) {
        const gchar *k = NULL, *v = NULL;
        if (data_tab_get(u, (guint)idx[0], &k, &v)) {
            gtk_entry_set_text(GTK_ENTRY(u->key_entry), k ? k : "");
            gtk_entry_set_text(GTK_ENTRY(u->val_entry), v ? v : "");
            update_gif_preview(u, v);
        }
    }
    if (path) gtk_tree_path_free(path);
}

#define GIF_PACK_URL "https://github.com/isthaison/gotv/releases/latest/download/gotv-gifs-pack.zip"

typedef struct {
    DataUi *ui;
    gboolean ok;
    gchar *msg;
} GifDlResult;

static gboolean on_gif_dl_done(gpointer data) {
    GifDlResult *r = data;
    DataUi *u = r->ui;
    u->dl_busy = FALSE;
    if (u->b_dl_gif) {
        gtk_widget_set_sensitive(u->b_dl_gif, TRUE);
        gtk_button_set_label(GTK_BUTTON(u->b_dl_gif), gtv_i18n("Tải GIF Dev", "Dev GIFs"));
    }
    if (r->ok) {
        gtv_tables_reload();
        data_refresh(u);
        data_restart_engines_if_active();
    }
    if (u->note && r->msg)
        gtk_label_set_text(GTK_LABEL(u->note), r->msg);
    g_free(r->msg);
    g_free(r);
    return G_SOURCE_REMOVE;
}

static gpointer gif_dl_worker(gpointer data) {
    DataUi *u = data;
    gchar *dir = gtv_gif_dir();
    g_mkdir_with_parents(dir, 0755);
    gchar *tmp = g_build_filename(g_get_tmp_dir(), "gotv-gifs-pack.zip", NULL);
    gchar *q_tmp = g_shell_quote(tmp);
    gchar *q_dir = g_shell_quote(dir);

    gchar *cmd = NULL;
    gchar *curl = g_find_program_in_path("curl");
    if (curl) {
        cmd = g_strdup_printf("%s -fsSL -o %s '%s' && unzip -oq %s -d %s",
                              curl, q_tmp, GIF_PACK_URL, q_tmp, q_dir);
        g_free(curl);
    } else {
        gchar *wget = g_find_program_in_path("wget");
        if (wget) {
            cmd = g_strdup_printf("%s -qO %s '%s' && unzip -oq %s -d %s",
                                  wget, q_tmp, GIF_PACK_URL, q_tmp, q_dir);
            g_free(wget);
        }
    }

    gboolean ok = FALSE;
    gint status = -1;
    if (cmd) {
        gchar *argv[] = { (gchar*)"/bin/sh", (gchar*)"-c", cmd, NULL };
        ok = g_spawn_sync(NULL, argv, NULL, G_SPAWN_DEFAULT, NULL, NULL, NULL, NULL, &status, NULL)
             && g_spawn_check_wait_status(status, NULL);
        g_free(cmd);
    }
    g_unlink(tmp);
    g_free(q_tmp);
    g_free(q_dir);
    g_free(tmp);
    g_free(dir);

    GifDlResult *res = g_new0(GifDlResult, 1);
    res->ui = u;
    res->ok = ok;
    res->msg = g_strdup(ok
        ? gtv_i18n("Đã tải xong bộ GIF Dev từ GitHub.", "Downloaded Dev GIF pack from GitHub.")
        : gtv_i18n("Không tải được bộ GIF Dev (cần curl/wget và unzip, hoặc kiểm tra mạng).",
                   "Failed to download Dev GIF pack (requires curl/wget and unzip)."));
    g_idle_add(on_gif_dl_done, res);
    return NULL;
}

static void on_dl_gif(GtkWidget *w, gpointer data) {
    (void)w;
    DataUi *u = data;
    if (u->dl_busy) return;
    u->dl_busy = TRUE;
    if (u->b_dl_gif) {
        gtk_widget_set_sensitive(u->b_dl_gif, FALSE);
        gtk_button_set_label(GTK_BUTTON(u->b_dl_gif), gtv_i18n("Đang tải...", "Downloading..."));
    }
    if (u->note)
        gtk_label_set_text(GTK_LABEL(u->note), gtv_i18n("Đang tải bộ GIF Dev từ GitHub...", "Downloading Dev GIF pack from GitHub..."));
    GThread *th = g_thread_new("gtv-gif-dl", gif_dl_worker, u);
    if (th) g_thread_unref(th);
}

static void on_save(GtkWidget *w, gpointer data) {
    DataUi *u = data;
    (void)w;
    gchar *key = g_strstrip(g_strdup(gtk_entry_get_text(GTK_ENTRY(u->key_entry))));
    gchar *val = g_strstrip(g_strdup(gtk_entry_get_text(GTK_ENTRY(u->val_entry))));
    gboolean ok = (u->tab == DATA_TAB_GIF)
        ? gtv_gif_set(key, val)
        : gtv_table_set(u->tab == DATA_TAB_EMOJI, key, val);
    if (!ok) {
        data_error(u, gtv_i18n("Khóa/giá trị không hợp lệ (khóa không chứa dấu cách hay dấu =, giá trị không rỗng).",
                               "Invalid key/value (key cannot contain spaces or '=', value cannot be empty)."));
    } else if (data_persist(u)) {
        data_refresh(u);
        update_gif_preview(u, val);
    }
    g_free(key);
    g_free(val);
}

static void on_pick_gif(GtkWidget *w, gpointer data) {
    DataUi *u = data;
    (void)w;
    GtkWidget *fc = gtk_file_chooser_dialog_new(
        gtv_i18n("Chọn ảnh GIF", "Select GIF files"),
        GTK_WINDOW(u->dlg), GTK_FILE_CHOOSER_ACTION_OPEN,
        gtv_i18n("_Hủy", "_Cancel"), GTK_RESPONSE_CANCEL,
        gtv_i18n("_Thêm", "_Add"), GTK_RESPONSE_ACCEPT,
        NULL);
    gtk_file_chooser_set_select_multiple(GTK_FILE_CHOOSER(fc), TRUE);
    GtkFileFilter *flt = gtk_file_filter_new();
    gtk_file_filter_set_name(flt, "Animated GIF (*.gif)");
    gtk_file_filter_add_pattern(flt, "*.gif");
    gtk_file_filter_add_pattern(flt, "*.GIF");
    gtk_file_chooser_add_filter(GTK_FILE_CHOOSER(fc), flt);

    if (gtk_dialog_run(GTK_DIALOG(fc)) == GTK_RESPONSE_ACCEPT) {
        GSList *files = gtk_file_chooser_get_filenames(GTK_FILE_CHOOSER(fc));
        gchar *gif_dir = gtv_gif_dir();
        g_mkdir_with_parents(gif_dir, 0755);
        guint added = 0;
        gchar *last_key = NULL, *last_base = NULL;
        for (GSList *it = files; it; it = it->next) {
            const gchar *src = (const gchar *)it->data;
            if (!src || !*src) continue;
            gchar *base = g_path_get_basename(src);
            gchar *dst = g_build_filename(gif_dir, base, NULL);
            gchar *bytes = NULL;
            gsize len = 0;
            if (g_strcmp0(src, dst) != 0 && g_file_get_contents(src, &bytes, &len, NULL)) {
                g_file_set_contents(dst, bytes, (gssize)len, NULL);
                g_free(bytes);
            }
            gsize blen = strlen(base);
            gchar *stem = (blen > 4) ? g_strndup(base, blen - 4) : g_strdup(base);
            for (gchar *c = stem; *c; c++) {
                if (g_ascii_isspace((guchar)*c) || *c == '=') *c = '_';
            }
            gchar *key = g_strdup_printf("::%s", stem);
            if (gtv_gif_set(key, base)) {
                added++;
                g_free(last_key); last_key = g_strdup(key);
                g_free(last_base); last_base = g_strdup(base);
            }
            g_free(key); g_free(stem); g_free(dst); g_free(base);
        }
        g_free(gif_dir);
        g_slist_free_full(files, g_free);
        if (added > 0 && data_persist(u)) {
            if (last_key) gtk_entry_set_text(GTK_ENTRY(u->key_entry), last_key);
            if (last_base) gtk_entry_set_text(GTK_ENTRY(u->val_entry), last_base);
            update_gif_preview(u, last_base);
            data_refresh(u);
        }
        g_free(last_key);
        g_free(last_base);
    }
    gtk_widget_destroy(fc);
}

static void on_delete(GtkWidget *w, gpointer data) {
    DataUi *u = data;
    (void)w;
    gint row = data_selected(u);
    if (row < 0) return;
    const gchar *k = NULL;
    if (!data_tab_get(u, (guint)row, &k, NULL) || !k) return;
    gchar *k_copy = g_strdup(k);
    gboolean removed = (u->tab == DATA_TAB_GIF)
        ? gtv_gif_remove(k_copy)
        : gtv_table_remove(u->tab == DATA_TAB_EMOJI, k_copy);
    g_free(k_copy);
    if (removed && data_persist(u)) {
        gtk_entry_set_text(GTK_ENTRY(u->key_entry), "");
        gtk_entry_set_text(GTK_ENTRY(u->val_entry), "");
        update_gif_preview(u, NULL);
        data_refresh(u);
    }
}

static void on_folder(GtkWidget *w, gpointer data) {
    DataUi *u = data;
    (void)w;
    gchar *dir = (u->tab == DATA_TAB_GIF)
        ? gtv_gif_dir()
        : gtv_user_path(g_get_user_config_dir(), NULL);
    if (dir && u->tab == DATA_TAB_GIF)
        g_mkdir_with_parents(dir, 0755);
    gchar *uri = g_filename_to_uri(dir, NULL, NULL);
    if (uri) {
        gtk_show_uri_on_window(GTK_WINDOW(u->dlg), uri, GDK_CURRENT_TIME, NULL);
        g_free(uri);
    }
    g_free(dir);
}

static GtkWidget *build_data_content(DataUi *u, GtkWindow *parent_win) {
    u->dlg = GTK_WIDGET(parent_win);
    GtkWidget *content = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);

    GtkWidget *typebox = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12);
    gtk_box_pack_start(GTK_BOX(content), typebox, FALSE, FALSE, 0);
    u->rb_macro = gtk_radio_button_new_with_label(NULL, gtv_i18n("Macro (gõ tắt)", "Macro (shortcuts)"));
    u->rb_emoji = gtk_radio_button_new_with_label_from_widget(
        GTK_RADIO_BUTTON(u->rb_macro), "Emoji");
    u->rb_gif = gtk_radio_button_new_with_label_from_widget(
        GTK_RADIO_BUTTON(u->rb_macro), "GIF (Dev)");
    g_signal_connect(u->rb_macro, "toggled", G_CALLBACK(on_type_toggled), u);
    g_signal_connect(u->rb_emoji, "toggled", G_CALLBACK(on_type_toggled), u);
    g_signal_connect(u->rb_gif, "toggled", G_CALLBACK(on_type_toggled), u);
    gtk_box_pack_start(GTK_BOX(typebox), u->rb_macro, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(typebox), u->rb_emoji, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(typebox), u->rb_gif, FALSE, FALSE, 0);

    GtkWidget *list_card = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_style_context_add_class(gtk_widget_get_style_context(list_card), "gtv-card");
    gtk_style_context_add_class(gtk_widget_get_style_context(list_card), "gtv-win");
    GtkWidget *scroll = gtk_scrolled_window_new(NULL, NULL);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll),
        GTK_POLICY_AUTOMATIC, GTK_POLICY_AUTOMATIC);
    gtk_widget_set_size_request(scroll, -1, 210);
    gtk_widget_set_vexpand(scroll, TRUE);
    gtk_box_pack_start(GTK_BOX(list_card), scroll, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(content), list_card, TRUE, TRUE, 0);
    u->store = gtk_list_store_new(3, G_TYPE_STRING, G_TYPE_STRING, GDK_TYPE_PIXBUF);
    u->view = gtk_tree_view_new_with_model(GTK_TREE_MODEL(u->store));
    g_object_unref(u->store);
    GtkCellRenderer *key_rend = gtk_cell_renderer_text_new();
    gtk_tree_view_insert_column_with_attributes(GTK_TREE_VIEW(u->view),
        -1, gtv_i18n("Từ gõ", "Shortcut"), key_rend, "text", 0, NULL);
    u->val_col = gtk_tree_view_column_new();
    gtk_tree_view_column_set_title(u->val_col, gtv_i18n("Nội dung", "Expansion"));
    u->val_text_rend = gtk_cell_renderer_text_new();
    u->val_pixbuf_rend = gtk_cell_renderer_pixbuf_new();
    g_object_set(u->val_pixbuf_rend, "xalign", 0.0f, "ypad", 3, "visible", FALSE, NULL);
    gtk_tree_view_column_pack_start(u->val_col, u->val_text_rend, TRUE);
    gtk_tree_view_column_add_attribute(u->val_col, u->val_text_rend, "text", 1);
    gtk_tree_view_column_pack_start(u->val_col, u->val_pixbuf_rend, FALSE);
    gtk_tree_view_column_add_attribute(u->val_col, u->val_pixbuf_rend, "pixbuf", 2);
    gtk_tree_view_append_column(GTK_TREE_VIEW(u->view), u->val_col);
    gtk_tree_view_set_headers_visible(GTK_TREE_VIEW(u->view), TRUE);
    gtk_tree_selection_set_mode(gtk_tree_view_get_selection(GTK_TREE_VIEW(u->view)),
        GTK_SELECTION_SINGLE);
    g_signal_connect(gtk_tree_view_get_selection(GTK_TREE_VIEW(u->view)), "changed",
        G_CALLBACK(on_selection_changed), u);
    gtk_container_add(GTK_CONTAINER(scroll), u->view);

    GtkWidget *form_card = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
    gtk_style_context_add_class(gtk_widget_get_style_context(form_card), "gtv-card");
    gtk_style_context_add_class(gtk_widget_get_style_context(form_card), "gtv-win");
    gtk_box_pack_start(GTK_BOX(content), form_card, FALSE, FALSE, 0);

    GtkWidget *form_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
    gtk_box_pack_start(GTK_BOX(form_card), form_row, FALSE, FALSE, 0);

    GtkWidget *form = gtk_grid_new();
    gtk_grid_set_row_spacing(GTK_GRID(form), 8);
    gtk_grid_set_column_spacing(GTK_GRID(form), 10);
    gtk_widget_set_hexpand(form, TRUE);
    gtk_box_pack_start(GTK_BOX(form_row), form, TRUE, TRUE, 0);
    gtk_grid_attach(GTK_GRID(form), gtk_label_new(gtv_i18n("Từ gõ:", "Shortcut:")), 0, 0, 1, 1);
    u->key_entry = gtk_entry_new();
    gtk_entry_set_max_length(GTK_ENTRY(u->key_entry), 255);
    gtk_widget_set_hexpand(u->key_entry, TRUE);
    gtk_grid_attach(GTK_GRID(form), u->key_entry, 1, 0, 1, 1);
    u->val_label = gtk_label_new(gtv_i18n("Nội dung:", "Expansion:"));
    gtk_grid_attach(GTK_GRID(form), u->val_label, 0, 1, 1, 1);
    u->val_entry = gtk_entry_new();
    gtk_entry_set_max_length(GTK_ENTRY(u->val_entry), 1023);
    gtk_widget_set_hexpand(u->val_entry, TRUE);
    gtk_grid_attach(GTK_GRID(form), u->val_entry, 1, 1, 1, 1);

    u->gif_preview = gtk_image_new();
    gtk_widget_set_size_request(u->gif_preview, 64, 64);
    gtk_box_pack_start(GTK_BOX(form_row), u->gif_preview, FALSE, FALSE, 0);

    GtkWidget *btns = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_box_pack_start(GTK_BOX(form_card), btns, FALSE, FALSE, 0);
    GtkWidget *b_save = gtk_button_new_with_label(gtv_i18n("Lưu", "Save"));
    u->b_pick_gif = gtk_button_new_with_label(gtv_i18n("Thêm GIF...", "Add GIFs..."));
    u->b_dl_gif = gtk_button_new_with_label(gtv_i18n("Tải GIF Dev", "Dev GIFs"));
    GtkWidget *b_del = gtk_button_new_with_label(gtv_i18n("Xóa", "Delete"));
    GtkWidget *b_folder = gtk_button_new_with_label(gtv_i18n("Mở thư mục", "Open folder"));
    gtk_style_context_add_class(gtk_widget_get_style_context(b_save), "suggested-action");
    gtk_style_context_add_class(gtk_widget_get_style_context(u->b_pick_gif), "gtv-btn");
    gtk_style_context_add_class(gtk_widget_get_style_context(u->b_dl_gif), "gtv-btn");
    gtk_style_context_add_class(gtk_widget_get_style_context(b_del), "gtv-btn");
    gtk_style_context_add_class(gtk_widget_get_style_context(b_folder), "gtv-btn");
    g_signal_connect(b_save, "clicked", G_CALLBACK(on_save), u);
    g_signal_connect(u->b_pick_gif, "clicked", G_CALLBACK(on_pick_gif), u);
    g_signal_connect(u->b_dl_gif, "clicked", G_CALLBACK(on_dl_gif), u);
    g_signal_connect(b_del, "clicked", G_CALLBACK(on_delete), u);
    g_signal_connect(b_folder, "clicked", G_CALLBACK(on_folder), u);
    gtk_box_pack_start(GTK_BOX(btns), b_save, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(btns), u->b_pick_gif, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(btns), u->b_dl_gif, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(btns), b_del, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(btns), b_folder, FALSE, FALSE, 0);

    u->note = gtk_label_new(gtv_i18n("Thay đổi lưu vào file riêng của bạn và tự động nạp lại cho IBus/Fcitx5.",
                                     "Changes are saved to your personal file and reloaded for IBus/Fcitx5."));
    gtk_style_context_add_class(gtk_widget_get_style_context(u->note), "gtv-card-sub");
    gtk_label_set_line_wrap(GTK_LABEL(u->note), TRUE);
    gtk_label_set_xalign(GTK_LABEL(u->note), 0.0);
    gtk_box_pack_start(GTK_BOX(content), u->note, FALSE, FALSE, 0);

    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(u->rb_macro), TRUE);
    data_refresh(u);
    return content;
}

GtkWidget *data_create_panel(GtkWindow *parent_win) {
    DataUi *u = g_new0(DataUi, 1);
    GtkWidget *content = build_data_content(u, parent_win);
    g_object_set_data_full(G_OBJECT(content), "gtv-data-ui", u, g_free);
    g_signal_connect_swapped(content, "map", G_CALLBACK(sync_tab_ui), u);
    return content;
}

void data_panel_select_tab(GtkWidget *panel, int tab) {
    if (!panel) return;
    DataUi *u = g_object_get_data(G_OBJECT(panel), "gtv-data-ui");
    if (!u) return;
    if (tab == DATA_TAB_GIF && u->rb_gif)
        gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(u->rb_gif), TRUE);
    else if (tab == DATA_TAB_EMOJI && u->rb_emoji)
        gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(u->rb_emoji), TRUE);
    else if (u->rb_macro)
        gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(u->rb_macro), TRUE);
    sync_tab_ui(u);
    data_refresh(u);
}

void data_show(GtkWindow *parent) {
    DataUi u = {0};
    GtkWidget *dlg = gtk_dialog_new_with_buttons(gtv_i18n("GoTV — Dữ liệu", "GoTV — Data"),
        parent, GTK_DIALOG_MODAL, gtv_i18n("_Đóng", "_Close"), GTK_RESPONSE_CLOSE, NULL);
    gtk_style_context_add_class(gtk_widget_get_style_context(dlg), "gtv-win");
    GtkWidget *dialog_area = gtk_dialog_get_content_area(GTK_DIALOG(dlg));
    gtk_style_context_add_class(gtk_widget_get_style_context(dialog_area), "gtv-win");
    gtk_window_set_default_size(GTK_WINDOW(dlg), 540, 460);
    GtkWidget *b_close = gtk_dialog_get_widget_for_response(GTK_DIALOG(dlg), GTK_RESPONSE_CLOSE);
    if (b_close) gtk_style_context_add_class(gtk_widget_get_style_context(b_close), "gtv-btn");

    GtkWidget *content = build_data_content(&u, GTK_WINDOW(dlg));
    gtk_container_set_border_width(GTK_CONTAINER(content), 14);
    gtk_box_pack_start(GTK_BOX(dialog_area), content, TRUE, TRUE, 0);

    gtk_widget_show_all(dlg);
    sync_tab_ui(&u);
    gtk_dialog_run(GTK_DIALOG(dlg));
    gtk_widget_destroy(dlg);
}
