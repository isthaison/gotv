#ifndef SETUP_H
#define SETUP_H

#include <windows.h>
#include <glib.h>

void gtv_setup_show(HWND parent);
void gtv_setup_show_charset(HWND parent);
void gtv_setup_show_data(HWND parent, int sub_tab);
void gtv_splash_show(void);
void gtv_splash_close(void);

#endif /* SETUP_H */
