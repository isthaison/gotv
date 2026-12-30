#ifndef GTV_DATA_H
#define GTV_DATA_H

#include <windows.h>

enum {
    GTV_DATA_TAB_MACRO = 0,
    GTV_DATA_TAB_EMOJI = 1,
    GTV_DATA_TAB_GIF   = 2
};

/* Embedded Macro/Emoji/GIF child pane inside the main Settings window. */
void gtv_data_pane_sync(HWND parent, RECT area, BOOL visible);
void gtv_data_pane_hide(void);
void gtv_data_pane_destroy(void);
void gtv_data_pane_select_tab(int tab);

/* Redirects to the embedded Macro/Emoji/GIF tab inside Settings. */
void gtv_data_show(HWND parent);

#endif /* GTV_DATA_H */
