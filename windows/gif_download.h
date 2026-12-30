#ifndef GTV_GIF_DOWNLOAD_H
#define GTV_GIF_DOWNLOAD_H

#include <windows.h>

/* Download the optional Dev GIF pack on demand (user clicks "Tải GIF Dev").
 *
 * The GIFs are deliberately NOT shipped inside the installer: the setup
 * payload stays code-only. Files are fetched over HTTPS with the system
 * WinHTTP stack (same proxy/TLS policy as Windows itself, no curl.exe child
 * process) from the repository at the tag matching this build
 * (raw.githubusercontent.com/isthaison/gotv/v<VERSION>/data/...), falling
 * back to main. Every file is validated (safe basename, *.gif, GIF8x magic,
 * size cap) before it is written into %APPDATA%\gotv\gifs\.
 *
 * Runs on a worker thread; when finished posts `msg` to `notify` with
 * WPARAM = number of GIFs installed/registered, LPARAM = 0 success, 1 error. */
void gtv_gif_pack_download_async(HWND notify, UINT msg);

/* TRUE while a download is in progress. */
BOOL gtv_gif_pack_downloading(void);

#endif /* GTV_GIF_DOWNLOAD_H */
