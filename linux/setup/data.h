#ifndef GTV_SETUP_DATA_H
#define GTV_SETUP_DATA_H
#include <gtk/gtk.h>
enum {
    GTV_DATA_TAB_MACRO = 0,
    GTV_DATA_TAB_EMOJI = 1,
    GTV_DATA_TAB_GIF   = 2
};
/* Embeddable Macro/Emoji/GIF manager panel for the main Settings window. */
GtkWidget *data_create_panel(GtkWindow *parent_win);
void data_panel_select_tab(GtkWidget *panel, int tab);
/* Standalone dialog wrapper (kept for compatibility). */
void data_show(GtkWindow *parent);
void data_restart_fcitx5_if_active(void);
#endif
