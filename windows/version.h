#ifndef GTV_VERSION_H
#define GTV_VERSION_H

/* Current Windows build version and canonical publisher metadata.
 * Bumped atomically by `./gtv.sh bump` together with windows/resource.rc,
 * windows/engine.rc, windows/app.manifest, windows/installer.iss, and Linux/macOS/Web files.
 * Tags like v1.0.3 are compared against GTV_VERSION by the self-updater. */
#define GTV_VERSION "1.0.3"
#define GTV_VERSION_STR "1.0.3.0"
#define GTV_VERSION_CSV 1,0,3,0

#define GTV_PUBLISHER        "Thai Son (isthaison)"
#define GTV_PRODUCT_NAME     "GoTV - Vietnamese Input Method"
#define GTV_COPYRIGHT        "Copyright (C) 2026 Thai Son (isthaison). MIT License"
#define GTV_TRADEMARKS       "GoTV / GoTiengViet"
#define GTV_HOMEPAGE         "https://github.com/isthaison/gotv"

#endif /* GTV_VERSION_H */
