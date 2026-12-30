#!/bin/bash
# GoTV developer entry point, same commands on every OS:
# Linux (make), Windows (MSYS2/MinGW Makefile.win + Inno Setup),
# macOS (clang core tests + GoTV.app bundle).
#
# Usage: ./gtv.sh <command> [args]
#   build [args...]   build + test for the current OS
#   test [args...]    run test suites for the current OS
#   vet               strict build + test (-Werror where supported)
#   clean             remove build trees (build/, release-pkg/)
#   install           install to the system (see per-OS notes in help)
#   install-fcitx5    install the already built Fcitx5 addon (Linux)
#   uninstall-fcitx5  remove the Fcitx5 addon (Linux)
#   uninstall         remove a previous install (best-effort clean)
#   package [VER]     build the OS-native installer (.deb/.exe/.zip)
#   bump X.Y.Z ["notes"]  bump version everywhere (single writer)
#   help              this help
#
# Windows: run inside MSYS2 MinGW 64-bit (or Git Bash with MinGW tools);
# `gtv.cmd` forwards cmd.exe calls here. Never passes /CLOSEAPPLICATIONS
# to the installer (it once killed Explorer -> black screen); in-use DLLs
# swap via restartreplace, finished by logoff/reboot.
set -euo pipefail
[[ -d /usr/bin ]] && export PATH="/mingw64/bin:/usr/bin:$PATH"
cd -- "$(dirname -- "$0")"

PROG='./gtv.sh'
PROJECT_CONF=project.conf
VERSION_FILE=VERSION

# Read single-source metadata from project.conf (KEY=VALUE, no eval/source).
conf_get() {
    local key="$1" fallback="${2:-}" val=""
    if [[ -f "$PROJECT_CONF" ]]; then
        val=$(sed -n "s/^${key}=//p" "$PROJECT_CONF" | head -n 1 | tr -d '\r')
    fi
    printf '%s' "${val:-$fallback}"
}

PROJECT_VERSION="$(conf_get VERSION "$(cat "$VERSION_FILE" 2>/dev/null || echo 0.8.0)")"
PROJECT_APP_NAME="$(conf_get APP_NAME 'GoTV')"
PROJECT_PRODUCT_NAME="$(conf_get PRODUCT_NAME 'GoTV - Vietnamese Input Method')"
PROJECT_PUBLISHER="$(conf_get PUBLISHER 'Thai Son (isthaison)')"
PROJECT_AUTHOR="$(conf_get AUTHOR "$PROJECT_PUBLISHER")"
PROJECT_COPYRIGHT="$(conf_get COPYRIGHT "Copyright (C) 2026 ${PROJECT_AUTHOR}. MIT License")"
PROJECT_TRADEMARKS="$(conf_get TRADEMARKS 'GoTV / GoTiengViet')"
PROJECT_LICENSE="$(conf_get LICENSE 'MIT')"
PROJECT_HOMEPAGE="$(conf_get HOMEPAGE 'https://github.com/isthaison/gotv')"
PROJECT_REPO="$(conf_get REPO 'isthaison/gotv')"

version() { printf '%s\n' "$PROJECT_VERSION"; }

detect_os() {
    case "$(uname -s | tr '[:upper:]' '[:lower:]')" in
        mingw*|msys*|cygwin*) echo windows ;;
        darwin*) echo mac ;;
        *) echo linux ;;
    esac
}
OS="$(detect_os)"

usage() {
    cat <<USAGE
Usage: $PROG <command> [args]   (OS detected: $OS)
  build [args...]   build + test (linux: make | windows: Makefile.win | mac: core + app)
  test [args...]    run test suites
  vet               strict build + test
  clean             remove build/ and release-pkg/
  install           install to system:
                      linux: sudo $PROG install (DESTDIR=... to stage only)
                      linux Fcitx5: make fcitx5 before sudo $PROG install
  install-fcitx5    install the built Fcitx5 addon separately
  uninstall-fcitx5  remove only the Fcitx5 addon
  uninstall         remove installed files + registry/task/profile leftovers
                      windows: build setup.exe + silent install + start app
                      mac: copy GoTV.app to ~/Library/Input Methods
  package [VER]     OS-native installer (linux: .deb | windows: setup.exe | mac: .zip)
  bump X.Y.Z ["notes"]  bump version everywhere (single writer)
  doctor            check the local install and print fixes (Linux focus)
  help              this help
USAGE
}

cmd_help() {
    usage
}

# ---------------- Linux ----------------

install_fcitx5_tree() {
    local build_dir="${BUILD_DIR:-build}/fcitx5"
    if [[ ! -f "$build_dir/cmake_install.cmake" ]]; then
        echo "Fcitx5 adapter chưa được build. Chạy: make fcitx5" >&2
        return 1
    fi
    DESTDIR="${DESTDIR:-}" cmake --install "$build_dir" --prefix /usr
    if [[ -f "$build_dir/install_manifest.txt" ]]; then
        install -Dm644 "$build_dir/install_manifest.txt" \
            "${DESTDIR:-}/usr/share/gotv/fcitx5-install-manifest"
    fi
}

remove_fcitx5_install() {
    local manifest="${DESTDIR:-}/usr/share/gotv/fcitx5-install-manifest"
    local installed
    if [[ ! -f "$manifest" ]]; then
        manifest="${BUILD_DIR:-build}/fcitx5/install_manifest.txt"
    fi
    [[ -f "$manifest" ]] || return 0
    while IFS= read -r installed; do
        [[ -n "$installed" ]] || continue
        case "$installed" in
            "${DESTDIR:-}"/*) rm -f -- "$installed" ;;
            /*) rm -f -- "${DESTDIR:-}$installed" ;;
        esac
    done < "$manifest"
    rm -f -- "${DESTDIR:-}/usr/share/gotv/fcitx5-install-manifest"
}

restart_fcitx5_sessions() {
    local sock uid user rundir active
    command -v fcitx5-remote >/dev/null 2>&1 || {
        echo 'Không tìm thấy fcitx5-remote; đăng xuất/đăng nhập để nạp adapter.'
        return 0
    }
    for sock in /run/user/*/bus; do
        [[ -S "$sock" ]] || continue
        uid=$(stat -c %u "$sock" 2>/dev/null || true)
        [[ -n "$uid" && "$uid" != 0 ]] || continue
        user=$(id -nu "$uid" 2>/dev/null || true)
        [[ -n "$user" ]] || continue
        rundir="/run/user/$uid"
        active=$(sudo -u "$user" env XDG_RUNTIME_DIR="$rundir" \
            DBUS_SESSION_BUS_ADDRESS="unix:path=$rundir/bus" \
            fcitx5-remote -n 2>/dev/null || true)
        if [[ -n "$active" ]]; then
            if sudo -u "$user" env XDG_RUNTIME_DIR="$rundir" \
                DBUS_SESSION_BUS_ADDRESS="unix:path=$rundir/bus" \
                fcitx5-remote -r >/dev/null 2>&1; then
                echo "Đã restart Fcitx5 cho $user."
            else
                echo "Chưa restart được Fcitx5 cho $user; chạy: fcitx5-remote -r"
            fi
        fi
    done
}

cmd_build_linux() {
    # Build and test the native C applications without starting a desktop session.
    make build test "$@"
}

cmd_test_linux() {
    make test "$@"
}

cmd_vet_linux() {
    make vet
}

cmd_clean_linux() {
    rm -rf -- build
}

# ---------------- Windows (MSYS2/MinGW) ----------------

# MSVC/Windows-SDK env leaking into MinGW g++ breaks system headers
# (DWORD/LARGE_INTEGER "does not name a type"); drop it for every build.
# MSYS2_ARG_CONV_EXCL keeps ISCC /Q /D... literal (CI does the same).
win_env() {
    unset INCLUDE LIB CPATH C_INCLUDE_PATH CPLUS_INCLUDE_PATH LIBRARY_PATH || true
    export PATH="/mingw64/bin:/usr/bin:$PATH"
    export MSYS2_ARG_CONV_EXCL="*"
}

win_make() {
    win_env
    local make_bin
    if command -v mingw32-make >/dev/null 2>&1; then make_bin=mingw32-make;
    elif command -v make >/dev/null 2>&1; then make_bin=make;
    else echo "gtv.sh: need mingw32-make (MSYS2 MinGW 64-bit)" >&2; exit 1; fi
    "$make_bin" -f Makefile.win "$@"
}

find_iscc() {
    if command -v iscc.exe >/dev/null 2>&1; then command -v iscc.exe; return 0; fi
    if command -v ISCC.exe >/dev/null 2>&1; then command -v ISCC.exe; return 0; fi
    local cands=(
        "$LOCALAPPDATA/Programs/Inno Setup 6/ISCC.exe"
        "/c/Program Files (x86)/Inno Setup 6/ISCC.exe"
        "/c/Program Files/Inno Setup 6/ISCC.exe"
    )
    local c
    for c in "${cands[@]}"; do [[ -x "$c" ]] && { echo "$c"; return 0; }; done
    echo "gtv.sh: Inno Setup (ISCC.exe) not found (choco install innosetup)" >&2
    return 1
}

win_setup_exe() { echo "gotv-$(version)-x64-setup.exe"; }

win_localappdata() {
    if [[ -n "${LOCALAPPDATA:-}" ]]; then
        echo "$LOCALAPPDATA" | tr -d '\r'
    elif [[ -n "${USERPROFILE:-}" ]]; then
        echo "$USERPROFILE\\AppData\\Local" | tr -d '\r'
    else
        cmd.exe //c "echo %LOCALAPPDATA%" 2>/dev/null | tr -d '\r'
    fi
}

# sha256 of one file, bare hex.
# Not `cmp`: `cmp` is in diffutils, which is NOT part of a base MSYS2 install,
# so it failed with 127 and every successful install was then reported as
# "không có hiệu lực". sha256sum is coreutils and always present.
# The sed matters: the MSYS build prefixes binary-mode output with a backslash
# ("\f16d…  *path"), so a plain `cut -d' ' -f1` yields "\f16d…" for a Windows
# path and "f16d…" for a POSIX one -- equal files, unequal strings.
win_sha256() {
    sha256sum "$1" 2>/dev/null | sed -e 's/^\\//' -e 's/[[:space:]].*$//'
}

# Wait for a Windows process pattern to exit. Inno GUI detaches right
# away, so blocking waits cannot be used; tasklist checks process names.
win_wait_pattern() {
    local pattern="$1" timeout="${2:-600}" waited=0
    sleep 8 # let the child spawn before the first check
    while (( waited < timeout )); do
        if ! tasklist.exe 2>/dev/null | grep -qi "$pattern"; then
            return 0
        fi
        sleep 10
        waited=$((waited + 10))
    done
    echo "gtv.sh: timed out waiting for *$pattern*" >&2
    return 1
}

cmd_build_windows() {
    win_make "$@"
    win_make test
}

cmd_test_windows() {
    win_make test "$@"
}

cmd_vet_windows() {
    # Makefile.win has no -Werror mode; same strict flags as CI plus tests.
    win_make test "$@"
}

cmd_clean_windows() {
    win_make clean
    rm -rf -- release-pkg
}

cmd_package_windows() {
    local ver; ver="$(version)"
    local vernum="$ver.0"
    win_make staging
    win_env
    if [[ -n "${GTV_SIGNING_CERT_PATH:-}" || -n "${STORE_SIGNING_CERT_PATH:-}" ]]; then
        powershell.exe -NoProfile -ExecutionPolicy Bypass -File tools/sign-windows-binaries.ps1 -Path release-pkg
        local sign_script
        sign_script="$(cygpath -w "$(pwd)/tools/sign-inno-output.ps1" 2>/dev/null || echo "$PWD/tools/sign-inno-output.ps1")"
        local sign_cmd="powershell.exe -NoProfile -File \$q$sign_script\$q \$f"
        "$(find_iscc)" /Q "/Sstore=$sign_cmd" "/DAppVersion=$ver" "/DAppVerNum=$vernum" "/DSourceDir=..\\release-pkg" /DSignInstaller windows/installer.iss
        powershell.exe -NoProfile -ExecutionPolicy Bypass -File tools/sign-windows-binaries.ps1 -Path "$(win_setup_exe)"
    else
        "$(find_iscc)" /Q "/DAppVersion=$ver" "/DAppVerNum=$vernum" "/DSourceDir=..\\release-pkg" windows/installer.iss
    fi
    echo "Đã đóng gói: $(win_setup_exe)"
}

# Fail fast when something still holds gtv_tsf.dll: replacing a loaded
# DLL hangs the installer on an unanswerable dialog in silent mode
# (and /CLOSEAPPLICATIONS once killed Explorer -> black screen).
# Prints holder names; returns 0 when free (or check impossible).
# $1 = installed gtv_tsf.dll full path (backslashes). Only that exact file
# blocks the installer; a dev copy under build\win held by IDEs is harmless.
win_dll_holders() {
    local target="$1"
    local base="${target##*\\}"
    base="${base##*/}"
    tasklist.exe //m "$base" 2>/dev/null \
        | tail -n +4 \
        | while read -r img rest; do [[ -n "$img" ]] && echo "$img"; done \
        | /usr/bin/sort -u \
        | grep -v -i -E '^(Image|===|setup|unins|powershell|pwsh|conhost|cmd|bash|mintty|windowsterminal|INFO:)' || true
}

win_appdir() {
    echo "$(win_localappdata)/Programs/GoTV"
}

# Preflight: side-by-side versions write into ver/<V>/ with restartreplace,
# so updates never need to block on loaded DLLs.
win_install_preflight() {
    return 0
}

cmd_install_windows() {
    local setup; setup="$(win_setup_exe)"
    [[ -f "$setup" ]] || cmd_package_windows
    local appdir0; appdir0="$(win_appdir)"
    local verv; verv="$(version)"
    if [[ -d "$appdir0" ]]; then
        win_install_preflight "$appdir0" || return 1
    fi
    # Preflight: an install aborted mid-replace leaves gtv_tsf.dll marked for
    # deletion - the file is still listed but every open fails with
    # ERROR_ACCESS_DENIED, so Inno cannot read its VERSIONINFO, decides it
    # must replace the stub, and DeleteFile then fails with code 5. The stub
    # only clears once every process holding it exits.
    if [[ -f "$appdir0/gtv_tsf.dll" ]] && ! head -c 2 "$appdir0/gtv_tsf.dll" >/dev/null 2>&1; then
        echo "gtv.sh: CẢNH BÁO: $appdir0/gtv_tsf.dll đang bị đánh dấu xoá" >&2
        echo "gtv.sh: (còn sót từ lần cài bị hủy). Cần đóng hết app đang dùng bàn phím" >&2
        echo "gtv.sh: hoặc đăng xuất/đăng nhập lại (tốt nhất là reboot), rồi chạy lại install." >&2
    fi
    win_env
    # NOTE: launch via cmd start /wait: detached from MSYS console handle
    # without spawning PowerShell (which triggers corporate Antivirus heuristics).
    local windir; windir="$(cygpath -w "$PWD")"
    local log="$PWD/setup-install.log"
    rm -f "$log"
    cmd.exe //c start "GoTV-Setup" /wait "$windir\\$setup" //VERYSILENT //NORESTART //LOG="$windir\\setup-install.log" || true
    local appdir; appdir="$appdir0"
    local installed="$appdir/ver/$verv/gotv.exe"
    local staged="release-pkg/ver/$verv/gotv.exe"
    if [[ ! -f "$installed" ]]; then
        echo "gtv.sh: install thất bại (thiếu payload $verv trong $appdir)" >&2
        echo "--- setup log tail ---" >&2
        tail -n 20 "$log" >&2 || true
        exit 1
    fi
    # Verify against what we just built. Existence alone proves nothing: a
    # rolled-back or cancelled install leaves the PREVIOUS payload in place,
    # and reporting success there starts the old tray. An unreadable hash is
    # treated as "cannot verify", never as a mismatch -- guessing wrong here
    # tells the user a good install failed.
    if [[ -f "$installed" && -f "$staged" ]]; then
        local sum_built sum_installed
        sum_built="$(win_sha256 "$staged")"
        sum_installed="$(win_sha256 "$installed")"
        if [[ -n "$sum_built" && -n "$sum_installed" && "$sum_built" != "$sum_installed" ]]; then
            echo "gtv.sh: install KHÔNG có hiệu lực: payload $verv trong $appdir không khớp bản vừa build" >&2
            echo "gtv.sh: installer đã rollback, hoặc tiến trình đang khóa file." >&2
            echo "--- setup log tail ---" >&2
            tail -n 20 "$log" >&2 || true
            exit 1
        fi
    fi
    echo "Đã cài: $appdir"
    local winapp="${appdir//\//\\}\\ver\\${verv}\\gotv.exe"
    # Takeover (not a second instance): if the postinstall entry already
    # started the tray, this just signals it and exits without any window.
    cmd.exe //c start "" "$winapp" --takeover || true
    echo "App khay đã chạy (bản mới tự tiếp quản, không cần đăng xuất)."
}

cmd_uninstall_windows() {
    local appdir unins
    appdir="$(win_appdir)"
    unins="$appdir/unins000.exe"
    if [[ -x "$unins" ]]; then
        taskkill //F //IM gotv.exe 2>/dev/null || true
        "$unins" /VERYSILENT /NORESTART &
        win_wait_pattern "unins000" 300 || true
    else
        echo "gtv.sh: không thấy $unins (chưa cài? vẫn dọn leftovers bên dưới)"
    fi
    # Old uninstallers predate the hardened [UninstallRun]: clean leftovers.
    reg delete "HKCU\\Software\\Microsoft\\Windows\\CurrentVersion\\Run" /v GoTV /f 2>/dev/null || true
    reg delete "HKCU\\Software\\Microsoft\\CTF\\TIP\\{E3B0C442-98FC-4F2E-9C8F-7B2A3E1D4C5B}" /f 2>/dev/null || true
    if schtasks //Query //TN GoTiengViet 2>/dev/null | grep -qi GoTiengViet; then
        schtasks //Delete //TN GoTiengViet //F 2>/dev/null || \
            echo "(task cũ còn sót, cần quyền admin: schtasks /Delete /TN GoTiengViet /F)"
    fi
    rm -rf "$appdir" 2>/dev/null || true
    if [[ -e "$appdir" ]]; then
        echo "Còn file bị khóa (DLL đang load) — đăng xuất/đăng nhập hoặc reboot để xóa nốt: $appdir"
    else
        echo "Đã gỡ sạch."
    fi
}

# ---------------- macOS ----------------

cmd_build_mac() {
    mkdir -p build/macos
    # shellcheck disable=SC2046
    clang -O2 -g -std=gnu11 -Wall -Wextra -Wno-unused-parameter \
        $(pkg-config --cflags glib-2.0 gio-2.0) -Iengine \
        tests/test_engine.c engine/*.c $(pkg-config --libs glib-2.0 gio-2.0) -lm \
        -o build/macos/test-engine
    # shellcheck disable=SC2046
    clang -O2 -g -std=gnu11 -Wall -Wextra -Wno-unused-parameter \
        $(pkg-config --cflags glib-2.0 gio-2.0) -Iengine \
        tests/test_support.c engine/*.c $(pkg-config --libs glib-2.0 gio-2.0) -lm \
        -o build/macos/test-support
    GTV_DATA_DIR="$PWD/data" ./build/macos/test-engine
    GTV_DATA_DIR="$PWD/data" ./build/macos/test-support
    mac_build_app
}

mac_build_app() {
    local app=build/macos/GoTV.app/Contents
    mkdir -p "$app/MacOS" "$app/Resources/data"
    # shellcheck disable=SC2046
    clang -O2 -g -Wall \
        $(pkg-config --cflags glib-2.0 gio-2.0) -Iengine \
        -framework Cocoa -framework InputMethodKit \
        engine/*.c macos/*.m $(pkg-config --libs glib-2.0 gio-2.0) -lm \
        -o "$app/MacOS/GoTV"
    cp macos/Info.plist "$app/Info.plist"
    printf 'APPL????' > "$app/PkgInfo"
    cp data/macros.txt data/emojis.txt data/gifs.txt data/config data/dict-*.txt \
        data/learned-corrections.txt \
        data/learned-words.txt "$app/Resources/data/"
    mkdir -p "$app/Resources/data/gifs" && cp data/gifs/*.gif "$app/Resources/data/gifs/"
    # A dSYM inside Contents/MacOS is not signable code, so drop it before signing.
    rm -rf -- "$app/MacOS/GoTV.dSYM"
    codesign --force --sign - build/macos/GoTV.app
    echo "Đã build: build/macos/GoTV.app"
}

cmd_test_mac() {
    [[ -x build/macos/test-engine ]] || cmd_build_mac
    GTV_DATA_DIR="$PWD/data" ./build/macos/test-engine
    GTV_DATA_DIR="$PWD/data" ./build/macos/test-support
}

cmd_vet_mac() {
    echo "vet(mac): strict core rebuild (-Werror)"
    mkdir -p build/macos/strict
    # shellcheck disable=SC2046
    clang -O2 -g -std=gnu11 -Wall -Wextra -Werror \
        $(pkg-config --cflags glib-2.0 gio-2.0) -Iengine \
        tests/test_engine.c engine/*.c $(pkg-config --libs glib-2.0 gio-2.0) -lm \
        -o build/macos/strict/test-engine
    GTV_DATA_DIR="$PWD/data" ./build/macos/strict/test-engine
}

cmd_clean_mac() {
    rm -rf -- build/macos
}

cmd_package_mac() {
    [[ -d build/macos/GoTV.app ]] || cmd_build_mac
    local out="gotv-$(version)-macos.zip"
    (cd build/macos && rm -f "$OLDPWD/$out" && zip -qry "$OLDPWD/$out" GoTV.app)
    echo "Đã đóng gói: $out"
}

cmd_install_mac() {
    [[ -d build/macos/GoTV.app ]] || cmd_build_mac
    local dest="$HOME/Library/Input Methods/GoTV.app"
    rm -rf -- "$dest"
    cp -R build/macos/GoTV.app "$dest"
    echo "Đã cài: $dest (đăng xuất/đăng nhập lại rồi thêm bàn phím GoTV)"
}

cmd_uninstall_mac() {
    rm -rf -- "$HOME/Library/Input Methods/GoTV.app"
    echo "Đã gỡ GoTV.app (giữ ~/.config/gotv)."
}

# ---------------- doctor ----------------

# Một dòng trạng thái: nhãn, OK/WARN/FAIL và gợi ý (nếu có).
doctor_report() {
    local label="$1" status="$2" hint="${3:-}"
    printf '  • %s: %s' "$label" "$status"
    [[ -n "$hint" ]] && printf '  → %s' "$hint"
    printf '\n'
}

doctor_check_file() {
    local label="$1" path="$2" hint="$3"
    if [[ -f "$path" ]]; then
        doctor_report "$label" "OK"
        return 0
    fi
    doctor_report "$label" "THIẾU" "$hint"
    return 1
}

cmd_doctor() {
    local problems=0
    echo "GoTV doctor — chẩn đoán cài đặt ($OS, bản repo $(version))"
    echo

    if [[ "$OS" != linux ]]; then
        echo "  Chẩn đoán chi tiết hiện chỉ hỗ trợ Linux."
        echo "  Windows: xem %LOCALAPPDATA%\\gotv\\update.log"
        echo "  macOS:   killall -9 GoTV rồi mở lại; xem docs/macos.md"
        return 0
    fi

    echo "Tệp hệ thống:"
    doctor_check_file "Engine IBus" /usr/libexec/ibus-engine-gotv \
        "cài lại: sudo ./gtv.sh install (hoặc ./install.sh)" || problems=$((problems+1))
    doctor_check_file "Bộ thiết lập (GUI)" /usr/libexec/ibus-setup-gotv \
        "cài lại: sudo ./gtv.sh install" || problems=$((problems+1))
    doctor_check_file "Lệnh gotv" /usr/bin/gotv \
        "cài lại: sudo ./gtv.sh install" || problems=$((problems+1))
    doctor_check_file "Khai báo IBus component" /usr/share/ibus/component/gotv.xml \
        "cài lại: sudo ./gtv.sh install" || problems=$((problems+1))
    doctor_check_file "Từ điển tiếng Việt" /usr/share/gotv/dict-vi.txt \
        "cài lại: sudo ./gtv.sh install" || problems=$((problems+1))

    echo
    echo "IBus:"
    if command -v ibus >/dev/null 2>&1; then
        doctor_report "Lệnh ibus" "OK"
        if pgrep -x ibus-daemon >/dev/null 2>&1; then
            doctor_report "ibus-daemon đang chạy" "OK"
        else
            doctor_report "ibus-daemon đang chạy" "KHÔNG" "chạy: ibus-daemon -drx"
            problems=$((problems+1))
        fi
        if [[ -n "${DBUS_SESSION_BUS_ADDRESS:-}" ]] && ibus list-engine 2>/dev/null | grep -qi gotv; then
            doctor_report "Engine GoTV đã đăng ký" "OK"
        else
            doctor_report "Engine GoTV đã đăng ký" "KHÔNG" "chạy: ibus restart"
            problems=$((problems+1))
        fi
    else
        doctor_report "IBus" "CHƯA CÀI" "sudo apt install ibus (hoặc dnf install ibus)"
        problems=$((problems+1))
    fi

    echo
    echo "Fcitx5:"
    if [[ -f /usr/lib/x86_64-linux-gnu/fcitx5/libgotv.so || -f /usr/lib64/fcitx5/libgotv.so ]]; then
        doctor_report "Adapter Fcitx5" "OK"
    else
        doctor_report "Adapter Fcitx5" "CHƯA CÀI" "tuỳ chọn: sudo ./gtv.sh install-fcitx5"
    fi

    echo
    echo "Cấu hình người dùng:"
    local config_dir="${XDG_CONFIG_HOME:-$HOME/.config}/gotv"
    if [[ -f "$config_dir/config" ]]; then
        doctor_report "Cấu hình" "OK" "$config_dir/config"
    else
        doctor_report "Cấu hình" "CHƯA CÓ" "chạy: gotv  (GUI sẽ tạo cấu hình mặc định)"
    fi
    if [[ -f "$config_dir/crash.log" || -f "${XDG_CACHE_HOME:-$HOME/.cache}/gotv/crash.log" ]]; then
        doctor_report "Crash log" "CÓ" "xem ${XDG_CACHE_HOME:-$HOME/.cache}/gotv/crash.log"
    fi

    echo
    if [[ "$problems" -gt 0 ]]; then
        echo "Tìm thấy $problems vấn đề. Làm theo gợi ý ở trên rồi chạy lại: $PROG doctor"
        return 1
    fi
    echo "Không phát hiện vấn đề. Nếu vẫn không gõ được:"
    echo "  1. Chạy: gotv        (thêm GoTV vào Input Sources)"
    echo "  2. Settings → Keyboard → Input Sources → + → Vietnamese → GoTV"
    echo "  3. Chuyển bộ gõ bằng Super+Space"
    return 0
}

# ---------------- dispatch ----------------

cmd_build() {
    case "$OS" in
        windows) cmd_build_windows "$@" ;;
        mac) cmd_build_mac "$@" ;;
        *) cmd_build_linux "$@" ;;
    esac
}

cmd_test() {
    case "$OS" in
        windows) cmd_test_windows "$@" ;;
        mac) cmd_test_mac "$@" ;;
        *) cmd_test_linux "$@" ;;
    esac
}

cmd_vet() {
    case "$OS" in
        windows) cmd_vet_windows ;;
        mac) cmd_vet_mac ;;
        *) cmd_vet_linux ;;
    esac
}

cmd_clean() {
    case "$OS" in
        windows) cmd_clean_windows ;;
        mac) cmd_clean_mac ;;
        *) cmd_clean_linux ;;
    esac
    # release-pkg/ is Windows staging; never system files or releases.
    rm -rf -- release-pkg
}

# DESTDIR supports package staging and verification without modifying the system.
cmd_install() {
    case "$OS" in
        windows) cmd_install_windows "$@" ; return ;;
        mac) cmd_install_mac "$@" ; return ;;
    esac
    cmd_install_linux "$@"
}

cmd_uninstall() {
    case "$OS" in
        windows) cmd_uninstall_windows "$@" ; return ;;
        mac) cmd_uninstall_mac "$@" ; return ;;
    esac
    cmd_uninstall_linux "$@"
}

cmd_package() {
    case "$OS" in
        windows) cmd_package_windows "$@" ; return ;;
        mac) cmd_package_mac "$@" ; return ;;
    esac
    cmd_package_linux "$@"
}

cmd_install_linux() {
    : "${BUILD_DIR:=build}"
    : "${DESTDIR:=}"
    if [[ -z "$DESTDIR" && "$EUID" -ne 0 ]]; then
        echo "Cần sudo: sudo $PROG install" >&2
        exit 1
    fi
    for binary in ibus-engine-gotv ibus-setup-gotv gotv-demo; do
        if [[ ! -f "$BUILD_DIR/$binary" ]]; then
            echo "Thiếu $BUILD_DIR/$binary. Chạy $PROG build trước." >&2
            exit 1
        fi
    done
    install -Dm755 "$BUILD_DIR/ibus-engine-gotv" "$DESTDIR/usr/libexec/ibus-engine-gotv"
    install -Dm755 "$BUILD_DIR/ibus-setup-gotv" "$DESTDIR/usr/libexec/ibus-setup-gotv"
    install -Dm755 "$BUILD_DIR/gotv-demo" "$DESTDIR/usr/bin/gotv-demo"
    install -Dm644 linux/ibus/gotv.xml "$DESTDIR/usr/share/ibus/component/gotv.xml"
    if [[ -f linux/ibus/gotv.metainfo.xml ]]; then
        install -Dm644 linux/ibus/gotv.metainfo.xml "$DESTDIR/usr/share/metainfo/gotv.metainfo.xml"
    fi
    if [[ -d linux/gnome-extension ]]; then
        extdir="$DESTDIR/usr/share/gnome-shell/extensions/gotv-focus@isthaison.github.io"
        install -Dm644 linux/gnome-extension/metadata.json "$extdir/metadata.json"
        install -Dm644 linux/gnome-extension/extension.js "$extdir/extension.js"
    fi
    if [[ -d linux/ibus/screenshots ]]; then
        install -d "$DESTDIR/usr/share/gotv/screenshots"
        for f in linux/ibus/screenshots/*.png; do
            [[ -f "$f" ]] && install -Dm644 "$f" "$DESTDIR/usr/share/gotv/screenshots/$(basename "$f")"
        done
    fi
    install -Dm644 linux/ibus/icons/gotv.svg "$DESTDIR/usr/share/icons/hicolor/scalable/apps/gotv.svg"
    install -Dm644 linux/ibus/icons/gotv-telex.svg "$DESTDIR/usr/share/icons/hicolor/scalable/apps/gotv-telex.svg"
    install -Dm644 linux/ibus/icons/gotv-vni.svg "$DESTDIR/usr/share/icons/hicolor/scalable/apps/gotv-vni.svg"
    install -Dm644 linux/ibus/icons/gotv.svg "$DESTDIR/usr/share/gotv/icons/gotv.svg"
    install -Dm644 linux/ibus/icons/gotv-telex.svg "$DESTDIR/usr/share/gotv/icons/gotv-telex.svg"
    install -Dm644 linux/ibus/icons/gotv-vni.svg "$DESTDIR/usr/share/gotv/icons/gotv-vni.svg"
    install -Dm644 data/macros.txt "$DESTDIR/usr/share/gotv/macros.txt"
    install -Dm644 data/emojis.txt "$DESTDIR/usr/share/gotv/emojis.txt"
    install -Dm644 data/gifs.txt "$DESTDIR/usr/share/gotv/gifs.txt"
    for gfile in data/gifs/*.gif; do
        [[ -f "$gfile" ]] && install -Dm644 "$gfile" "$DESTDIR/usr/share/gotv/gifs/$(basename "$gfile")"
    done
    install -Dm644 data/config "$DESTDIR/usr/share/gotv/config"
    for dfile in data/dict-*.txt; do
        [[ -f "$dfile" ]] && install -Dm644 "$dfile" "$DESTDIR/usr/share/gotv/$(basename "$dfile")"
    done
    install -Dm644 data/learned-corrections.txt "$DESTDIR/usr/share/gotv/learned-corrections.txt"
    install -Dm644 data/learned-words.txt "$DESTDIR/usr/share/gotv/learned-words.txt"
    local fcitx5_installed=0
    if [[ "${GTV_SKIP_FCITX5:-0}" != 1 && -f "$BUILD_DIR/fcitx5/cmake_install.cmake" ]]; then
        install_fcitx5_tree
        fcitx5_installed=1
    fi
    for size in 16 22 24 32 48 64 128 256; do
        directory="$DESTDIR/usr/share/icons/hicolor/${size}x${size}/apps"
        mkdir -p "$directory"
        rsvg-convert -w "$size" -h "$size" linux/ibus/icons/gotv.svg -o "$directory/gotv.png"
        rsvg-convert -w "$size" -h "$size" linux/ibus/icons/gotv-telex.svg -o "$directory/gotv-telex.png"
        rsvg-convert -w "$size" -h "$size" linux/ibus/icons/gotv-vni.svg -o "$directory/gotv-vni.png"
    done
    for size in 48 256; do
        name=gotv.png
        [[ "$size" == 256 ]] && name=gotv-256.png
        rsvg-convert -w "$size" -h "$size" linux/ibus/icons/gotv.svg -o "$DESTDIR/usr/share/gotv/icons/$name"
    done
    # Icon khay theo mode (T đỏ = Telex, V đỏ = VNI như bản Windows):
    # GNOME chỉ hiện icon nên nhìn là biết mode, kèm label Telex/VNI bên cạnh.
    for size in 48 256; do
        rsvg-convert -w "$size" -h "$size" linux/ibus/icons/gotv-telex.svg -o "$DESTDIR/usr/share/gotv/icons/gotv-telex-$size.png"
        rsvg-convert -w "$size" -h "$size" linux/ibus/icons/gotv-vni.svg -o "$DESTDIR/usr/share/gotv/icons/gotv-vni-$size.png"
    done
    mkdir -p "$DESTDIR/usr/bin" "$DESTDIR/usr/share/applications" "$DESTDIR/etc/xdg/autostart"
    ln -sfn /usr/libexec/ibus-setup-gotv "$DESTDIR/usr/bin/gotv"
    if [[ -z "$DESTDIR" ]]; then
        # Clean up legacy manual/package gotiengviet system files on upgrade.
        if dpkg -s gotiengviet >/dev/null 2>&1; then
            dpkg --remove gotiengviet >/dev/null 2>&1 || true
        fi
        rm -f /usr/libexec/ibus-engine-gotiengviet \
            /usr/libexec/ibus-setup-gotiengviet \
            /usr/bin/gotiengviet-demo \
            /usr/bin/gotiengviet \
            /usr/local/bin/gotiengviet \
            /usr/local/bin/gotiengviet-demo \
            /usr/share/ibus/component/gotiengviet.xml \
            /usr/share/metainfo/gotiengviet.metainfo.xml \
            /usr/share/icons/hicolor/scalable/apps/gotiengviet.svg \
            /usr/share/icons/hicolor/scalable/apps/gotiengviet-telex.svg \
            /usr/share/icons/hicolor/scalable/apps/gotiengviet-vni.svg \
            /usr/share/applications/gotiengviet.desktop \
            /etc/xdg/autostart/gotiengviet.desktop
        rm -rf /usr/share/gotiengviet
        for size in 16 22 24 32 48 64 128 256; do
            rm -f "/usr/share/icons/hicolor/${size}x${size}/apps/gotiengviet.png"
            rm -f "/usr/share/icons/hicolor/${size}x${size}/apps/gotiengviet-telex.png"
            rm -f "/usr/share/icons/hicolor/${size}x${size}/apps/gotiengviet-vni.png"
        done
        mkdir -p /usr/local/bin
        ln -sfn /usr/bin/gotv /usr/local/bin/gotv
        ln -sfn /usr/bin/gotv-demo /usr/local/bin/gotv-demo
    fi
    cat > "$DESTDIR/usr/share/applications/gotv.desktop" <<'DESKTOP'
[Desktop Entry]
Name=GoTV
GenericName=Vietnamese Input
Comment=Gõ tiếng Việt Telex/VNI
Exec=/usr/bin/gotv
Icon=gotv
Terminal=false
Type=Application
Categories=Utility;
Keywords=unikey;telex;vni;vietnamese;gotv;
StartupNotify=true
StartupWMClass=gotv
DESKTOP
    cat > "$DESTDIR/etc/xdg/autostart/gotv.desktop" <<'DESKTOP'
[Desktop Entry]
Name=GoTV
Comment=GoTV indicator
Exec=/usr/bin/gotv --tray
Icon=gotv
Terminal=false
Type=Application
X-GNOME-Autostart-enabled=true
DESKTOP
    if [[ -z "$DESTDIR" ]]; then
        gtk-update-icon-cache -f -t /usr/share/icons/hicolor || true
        update-desktop-database /usr/share/applications || true
        restart_ibus_sessions
        if [[ "$fcitx5_installed" == 1 ]]; then
            restart_fcitx5_sessions
            echo 'Đã cài GoTV cho IBus và Fcitx5. Thêm GoTV trong cấu hình input method.'
        else
            echo 'Đã cài GoTV cho IBus. Muốn dùng Fcitx5: make fcitx5 rồi chạy sudo ./gtv.sh install-fcitx5.'
        fi
    else
        echo "Đã tạo cây cài đặt: $DESTDIR"
    fi
}

cmd_install_fcitx5_linux() {
    : "${BUILD_DIR:=build}"
    : "${DESTDIR:=}"
    if [[ -z "$DESTDIR" && "$EUID" -ne 0 ]]; then
        echo "Cần sudo: sudo $PROG install-fcitx5" >&2
        exit 1
    fi
    if [[ -z "$DESTDIR" && ! -d /usr/share/gotv ]]; then
        echo "Cài GoTV trước bằng: sudo $PROG install" >&2
        exit 1
    fi
    install_fcitx5_tree
    if [[ -z "$DESTDIR" ]]; then
        restart_fcitx5_sessions
        echo 'Đã cài adapter Fcitx5. Chọn GoTV trong cấu hình Fcitx5.'
    fi
}

# Restart IBus trong từng phiên desktop đang hoạt động để nhận engine mới
# mà không cần đăng xuất. Không bao giờ làm fail cài đặt; báo cáo từng user.
restart_ibus_sessions() {
    local sock rundir uid user t u dup
    local -a candidates=() users=()
    command -v ibus >/dev/null 2>&1 || {
        echo 'Chưa cài gói ibus nên bỏ qua restart (cài ibus rồi chạy: ibus restart).'
        return 0
    }
    if [[ -n "${SUDO_USER:-}" && "$SUDO_USER" != root ]]; then
        candidates+=("$SUDO_USER")
    else
        # Đăng nhập root trực tiếp: quét mọi session bus đang hoạt động.
        for sock in /run/user/*/bus; do
            [[ -S "$sock" ]] || continue
            uid=$(stat -c %u "$sock" 2>/dev/null || true)
            [[ -n "$uid" && "$uid" != 0 ]] || continue
            user=$(id -nu "$uid" 2>/dev/null || true)
            [[ -n "$user" ]] && candidates+=("$user")
        done
    fi
    if [[ ${#candidates[@]} -gt 0 ]]; then
        for t in "${candidates[@]}"; do
            dup=""
            for u in "${users[@]}"; do [[ "$u" == "$t" ]] && dup=1; done
            [[ -z "$dup" ]] && users+=("$t")
        done
    fi
    if [[ ${#users[@]} -eq 0 ]]; then
        echo 'Không thấy phiên desktop nào để restart IBus (đăng nhập desktop rồi chạy: ibus restart).'
        return 0
    fi
    for u in "${users[@]}"; do
        uid=$(id -u "$u" 2>/dev/null || true)
        [[ -n "$uid" ]] || continue
        rundir="/run/user/$uid"
        [[ -S "$rundir/bus" ]] || continue
        echo "Restart IBus cho $u..."
        if sudo -u "$u" env XDG_RUNTIME_DIR="$rundir" \
                DBUS_SESSION_BUS_ADDRESS="unix:path=$rundir/bus" \
                ibus restart >/dev/null 2>&1 \
            && sudo -u "$u" env XDG_RUNTIME_DIR="$rundir" \
                DBUS_SESSION_BUS_ADDRESS="unix:path=$rundir/bus" \
                ibus list-engine 2>/dev/null | grep -q gotv; then
            echo "IBus đã nhận engine GoTV cho $u."
        else
            echo "Chưa xong cho $u (thử đăng xuất/đăng nhập lại, hoặc chạy tay: ibus restart)."
        fi
        if command -v gnome-extensions >/dev/null 2>&1; then
            sudo -u "$u" env XDG_RUNTIME_DIR="$rundir" \
                DBUS_SESSION_BUS_ADDRESS="unix:path=$rundir/bus" \
                gnome-extensions enable gotv-focus@isthaison.github.io >/dev/null 2>&1 || true
        fi
    done
    return 0
}

# Mirror of cmd_install_linux: remove exactly what install laid down.
# User data (~/.config/gotv) is kept.
cmd_uninstall_linux() {
    : "${DESTDIR:=}"
    if [[ -z "$DESTDIR" && "$EUID" -ne 0 ]]; then
        echo "Cần sudo: sudo $PROG uninstall" >&2
        exit 1
    fi
    local fcitx5_was_installed=0
    [[ -f "$DESTDIR/usr/share/gotv/fcitx5-install-manifest" ]] && fcitx5_was_installed=1
    remove_fcitx5_install
    rm -f "$DESTDIR/usr/libexec/ibus-engine-gotv" \
        "$DESTDIR/usr/libexec/ibus-setup-gotv" \
        "$DESTDIR/usr/bin/gotv-demo" \
        "$DESTDIR/usr/bin/gotv" \
        "$DESTDIR/usr/local/bin/gotv" \
        "$DESTDIR/usr/local/bin/gotv-demo" \
        "$DESTDIR/usr/share/ibus/component/gotv.xml" \
        "$DESTDIR/usr/share/metainfo/gotv.metainfo.xml" \
        "$DESTDIR/usr/share/icons/hicolor/scalable/apps/gotv.svg" \
        "$DESTDIR/usr/share/icons/hicolor/scalable/apps/gotv-telex.svg" \
        "$DESTDIR/usr/share/icons/hicolor/scalable/apps/gotv-vni.svg" \
        "$DESTDIR/usr/share/applications/gotv.desktop" \
        "$DESTDIR/etc/xdg/autostart/gotv.desktop"
    rm -rf "$DESTDIR/usr/share/gotv" \
        "$DESTDIR/usr/share/gnome-shell/extensions/gotv-focus@isthaison.github.io"
    for size in 16 22 24 32 48 64 128 256; do
        rm -f "$DESTDIR/usr/share/icons/hicolor/${size}x${size}/apps/gotv.png"
        rm -f "$DESTDIR/usr/share/icons/hicolor/${size}x${size}/apps/gotv-telex.png"
        rm -f "$DESTDIR/usr/share/icons/hicolor/${size}x${size}/apps/gotv-vni.png"
    done
    if [[ -z "$DESTDIR" ]]; then
        gtk-update-icon-cache -f -t /usr/share/icons/hicolor || true
        update-desktop-database /usr/share/applications || true
        restart_ibus_sessions
        if [[ "$fcitx5_was_installed" == 1 ]]; then
            restart_fcitx5_sessions
        fi
        echo 'Đã gỡ. Giữ nguyên ~/.config/gotv.'
    else
        echo "Đã gỡ khỏi cây staging: $DESTDIR"
    fi
}

cmd_uninstall_fcitx5_linux() {
    : "${DESTDIR:=}"
    if [[ -z "$DESTDIR" && "$EUID" -ne 0 ]]; then
        echo "Cần sudo: sudo $PROG uninstall-fcitx5" >&2
        exit 1
    fi
    remove_fcitx5_install
    if [[ -z "$DESTDIR" ]]; then
        restart_fcitx5_sessions
        echo 'Đã gỡ adapter Fcitx5 (giữ nguyên GoTV cho IBus và cấu hình cá nhân).'
    fi
}

cmd_package_linux() {
    local version="${1:-$(version)-1}"
    architecture=$(dpkg --print-architecture)
    dpkg --validate-version "$version"
    make build test fcitx5
    staging=$(mktemp -d /tmp/gotv-package.XXXXXX)
    fcitx5_staging=$(mktemp -d /tmp/gotv-fcitx5-package.XXXXXX)
    chmod 755 "$staging"
    chmod 755 "$fcitx5_staging"
    trap 'rm -rf -- "$staging" "$fcitx5_staging"' EXIT
    GTV_SKIP_FCITX5=1 DESTDIR="$staging" cmd_install
    mkdir -p "$staging/DEBIAN"
    cat > "$staging/DEBIAN/control" <<CONTROL
Package: gotv
Replaces: gotiengviet
Conflicts: gotiengviet
Provides: gotiengviet
Version: $version
Section: utils
Priority: optional
Architecture: $architecture
Depends: libglib2.0-0, libgtk-3-0, libgdk-pixbuf-2.0-0, libayatana-appindicator3-1
Recommends: curl, libnotify-bin
Suggests: ibus, libibus-1.0-5
Maintainer: $PROJECT_PUBLISHER <$PROJECT_HOMEPAGE>
Homepage: $PROJECT_HOMEPAGE
Description: Vietnamese Telex/VNI input method in native C
  Shared C input engine, GTK settings, indicator, spelling and macro support.
  Offline dictionary suggestions, updated from GitHub; no Go runtime is required.
CONTROL
    cat > "$staging/DEBIAN/postinst" <<'POST'
#!/bin/sh
set -e
if command -v gtk-update-icon-cache >/dev/null; then
    gtk-update-icon-cache -f -t /usr/share/icons/hicolor || true
fi
if command -v update-desktop-database >/dev/null; then
    update-desktop-database /usr/share/applications || true
fi
rm -f /usr/local/bin/gotiengviet /usr/local/bin/gotiengviet-demo 2>/dev/null || true
mkdir -p /usr/local/bin 2>/dev/null || true
ln -sfn /usr/bin/gotv /usr/local/bin/gotv 2>/dev/null || true
ln -sfn /usr/bin/gotv-demo /usr/local/bin/gotv-demo 2>/dev/null || true
POST
    chmod -R u=rwX,go=rX "$staging"
    chmod 755 "$staging/DEBIAN"
    chmod 755 "$staging/DEBIAN/postinst"
    output="gotv_${version}_${architecture}.deb"
    dpkg-deb --root-owner-group --build "$staging" "$output"
    echo "Đã đóng gói: $output"

    DESTDIR="$fcitx5_staging" cmake --install build/fcitx5 --prefix /usr
    mkdir -p "$fcitx5_staging/DEBIAN"
    cat > "$fcitx5_staging/DEBIAN/control" <<CONTROL
Package: gotv-fcitx5
Depends: gotv (= $version), fcitx5
Version: $version
Section: utils
Priority: optional
Architecture: $architecture
Maintainer: $PROJECT_PUBLISHER <$PROJECT_HOMEPAGE>
Homepage: $PROJECT_HOMEPAGE
Description: GoTV native input method adapter for Fcitx5
 Native Fcitx5 addon using the shared GoTV Telex/VNI engine.
CONTROL
    chmod -R u=rwX,go=rX "$fcitx5_staging"
    chmod 755 "$fcitx5_staging/DEBIAN"
    output="gotv-fcitx5_${version}_${architecture}.deb"
    dpkg-deb --root-owner-group --build "$fcitx5_staging" "$output"
    echo "Đã đóng gói: $output"
}

# Sync every platform manifest/header/packaging file from project.conf
# (single source of truth for version, author, publisher, copyright, license).
cmd_sync_meta() {
    local ver pub auth prod copy tm lic url repo csv
    local pkg_id appstream_id dev_id win_asm_id win_inno_id ibus_id mac_id
    ver="$(conf_get VERSION "$PROJECT_VERSION")"
    pub="$(conf_get PUBLISHER "$PROJECT_PUBLISHER")"
    auth="$(conf_get AUTHOR "$pub")"
    prod="$(conf_get PRODUCT_NAME "$PROJECT_PRODUCT_NAME")"
    copy="$(conf_get COPYRIGHT "$PROJECT_COPYRIGHT")"
    tm="$(conf_get TRADEMARKS "$PROJECT_TRADEMARKS")"
    lic="$(conf_get LICENSE "$PROJECT_LICENSE")"
    url="$(conf_get HOMEPAGE "$PROJECT_HOMEPAGE")"
    repo="$(conf_get REPO "$PROJECT_REPO")"
    pkg_id="$(conf_get PACKAGE_ID 'isthaison.GoTV')"
    appstream_id="$(conf_get APPSTREAM_ID 'io.github.isthaison.gotv')"
    dev_id="$(conf_get DEVELOPER_ID 'io.github.isthaison')"
    win_asm_id="$(conf_get WIN_ASSEMBLY_ID "$appstream_id")"
    win_inno_id="$(conf_get WIN_INNO_APP_ID '{{2dd52301-591f-470a-a8ca-06381a0169d8}}')"
    ibus_id="$(conf_get LINUX_IBUS_ID 'org.freedesktop.IBus.GoTV')"
    mac_id="$(conf_get MACOS_BUNDLE_ID "$appstream_id")"
    [[ "$ver" =~ ^[0-9]+\.[0-9]+\.[0-9]+$ ]] || { echo "sync-meta: invalid VERSION='$ver' in $PROJECT_CONF" >&2; exit 1; }
    csv="$(echo "$ver" | tr . ,),0"

    # Escape replacement chars for sed (| delimiter).
    sed_esc() { printf '%s' "$1" | sed -e 's/[\\&|]/\\&/g'; }
    local e_pub e_auth e_prod e_copy e_tm e_lic e_url e_repo
    local e_pkg e_appstream e_dev e_win_asm e_win_inno e_ibus e_mac
    e_pub="$(sed_esc "$pub")"
    e_auth="$(sed_esc "$auth")"
    e_prod="$(sed_esc "$prod")"
    e_copy="$(sed_esc "$copy")"
    e_tm="$(sed_esc "$tm")"
    e_lic="$(sed_esc "$lic")"
    e_url="$(sed_esc "$url")"
    e_repo="$(sed_esc "$repo")"
    e_pkg="$(sed_esc "$pkg_id")"
    e_appstream="$(sed_esc "$appstream_id")"
    e_dev="$(sed_esc "$dev_id")"
    e_win_asm="$(sed_esc "$win_asm_id")"
    e_win_inno="$(sed_esc "$win_inno_id")"
    e_ibus="$(sed_esc "$ibus_id")"
    e_mac="$(sed_esc "$mac_id")"

    printf '%s\n' "$ver" > VERSION

    # ── Windows ──────────────────────────────────────────────────────────────
    sed -i -E "s|#define GTV_VERSION([[:space:]]+)\"[^\"]*\"|#define GTV_VERSION\\1\"$ver\"|" windows/version.h
    sed -i -E "s|#define GTV_VERSION_STR([[:space:]]+)\"[^\"]*\"|#define GTV_VERSION_STR\\1\"$ver.0\"|" windows/version.h
    sed -i -E "s|#define GTV_VERSION_CSV([[:space:]]+)[0-9,]+|#define GTV_VERSION_CSV\\1$csv|" windows/version.h
    sed -i "s|Tags like v[0-9.]*|Tags like v$ver|" windows/version.h
    sed -i -E "s|#define GTV_PUBLISHER([[:space:]]+)\"[^\"]*\"|#define GTV_PUBLISHER\\1\"$e_pub\"|" windows/version.h
    sed -i -E "s|#define GTV_PRODUCT_NAME([[:space:]]+)\"[^\"]*\"|#define GTV_PRODUCT_NAME\\1\"$e_prod\"|" windows/version.h
    sed -i -E "s|#define GTV_COPYRIGHT([[:space:]]+)\"[^\"]*\"|#define GTV_COPYRIGHT\\1\"$e_copy\"|" windows/version.h
    sed -i -E "s|#define GTV_TRADEMARKS([[:space:]]+)\"[^\"]*\"|#define GTV_TRADEMARKS\\1\"$e_tm\"|" windows/version.h
    sed -i -E "s|#define GTV_HOMEPAGE([[:space:]]+)\"[^\"]*\"|#define GTV_HOMEPAGE\\1\"$e_url\"|" windows/version.h

    sed -i -E "s|(<assemblyIdentity version=\")[0-9.]+(\" processorArchitecture=\"\\*\" name=\")[^\"]+(\")|\\1$ver.0\\2${e_win_asm}\\3|" windows/app.manifest
    sed -i "s|<description>[^<]*</description>|<description>${e_prod} (${e_auth})</description>|" windows/app.manifest

    sed -i -E "s|^FILEVERSION[ \t]+[0-9,]+|FILEVERSION     $csv|" windows/resource.rc
    sed -i -E "s|^PRODUCTVERSION[ \t]+[0-9,]+|PRODUCTVERSION  $csv|" windows/resource.rc
    sed -i -E "s/(VALUE \"(File|Product)Version\", \")[0-9.]+/\\1$ver.0/" windows/resource.rc

    sed -i "s|#define AppVersion \".*\"|#define AppVersion \"$ver\"|" windows/installer.iss
    sed -i "s|#define AppVerNum \".*\"|#define AppVerNum \"$ver.0\"|" windows/installer.iss
    sed -i "s|#define AppId \".*\"|#define AppId \"${e_win_inno}\"|" windows/installer.iss
    sed -i "s|^VersionInfoCompany=.*|VersionInfoCompany=${e_pub}|" windows/installer.iss
    sed -i "s|^VersionInfoCopyright=.*|VersionInfoCopyright=${e_copy}|" windows/installer.iss
    sed -i "s|^VersionInfoProductName=.*|VersionInfoProductName=${e_prod}|" windows/installer.iss
    sed -i "s|^AppPublisher=.*|AppPublisher=${e_pub}|" windows/installer.iss
    sed -i "s|^AppPublisherURL=.*|AppPublisherURL=${e_url}|" windows/installer.iss
    sed -i "s|^AppSupportURL=.*|AppSupportURL=${e_url}/issues|" windows/installer.iss
    sed -i "s|^AppUpdatesURL=.*|AppUpdatesURL=${e_url}/releases|" windows/installer.iss
    sed -i "s|^AppReadmeFile=.*|AppReadmeFile=${e_url}#readme|" windows/installer.iss
    # installer.iss carries Vietnamese shortcut names: keep UTF-8 with BOM.
    if [ "$(head -c 3 windows/installer.iss)" != "$(printf '\xef\xbb\xbf')" ]; then
        printf '\xef\xbb\xbf' | cat - windows/installer.iss > windows/installer.iss.new
        mv windows/installer.iss.new windows/installer.iss
    fi

    for yf in packaging/winget/template/*.yaml; do
        [[ -f "$yf" ]] || continue
        sed -i "s|^PackageIdentifier: .*|PackageIdentifier: ${e_pkg}|" "$yf"
        sed -i "s|^Publisher: .*|Publisher: ${e_pub}|" "$yf"
        sed -i "s|^PublisherUrl: .*|PublisherUrl: ${e_url}|" "$yf"
        sed -i "s|^PublisherSupportUrl: .*|PublisherSupportUrl: ${e_url}/issues|" "$yf"
        sed -i "s|^Author: .*|Author: ${e_auth}|" "$yf"
        sed -i "s|^License: .*|License: ${e_lic}|" "$yf"
        sed -i "s|^LicenseUrl: .*|LicenseUrl: ${e_url}/blob/main/LICENSE|" "$yf"
        sed -i "s|^Copyright: .*|Copyright: Copyright (c) ${e_auth}|" "$yf"
        sed -i "s|^CopyrightUrl: .*|CopyrightUrl: ${e_url}/blob/main/LICENSE|" "$yf"
        sed -i "s|^ReleaseNotesUrl: .*|ReleaseNotesUrl: ${e_url}/releases/tag/v__VERSION__|" "$yf"
        sed -i "s|^  InstallerUrl: .*|  InstallerUrl: ${e_url}/releases/download/v__VERSION__/gotv-__VERSION__-x64-setup.exe|" "$yf"
    done

    # ── Linux ────────────────────────────────────────────────────────────────
    sed -i "s|<name>org\.freedesktop\.IBus\.[^<]*</name>|<name>${e_ibus}</name>|" linux/ibus/gotv.xml
    sed -i "s|<version>[^<]*</version>|<version>$ver</version>|" linux/ibus/gotv.xml
    sed -i "s|<author>[^<]*</author>|<author>${e_auth}</author>|" linux/ibus/gotv.xml
    sed -i "s|<license>[^<]*</license>|<license>${e_lic}</license>|" linux/ibus/gotv.xml
    sed -i "s|<homepage>[^<]*</homepage>|<homepage>${e_url}</homepage>|" linux/ibus/gotv.xml

    sed -i -E "s|(ibus_component_new\\(\")[^\"]+(\",\"GoTV Engine \\(thuần hệ thống\\)\",\")[^\"]+(\",\")[^\"]+(\",\")[^\"]+(\",\")[^\"]+(\")|\\1${e_ibus}\\2$ver\\3${e_lic}\\4${e_auth}\\5${e_url}\\6|" linux/ibus/engine.c
    sed -i -E "s|(ibus_bus_request_name\\(bus,\")[^\"]+(\")|\\1${e_ibus}\\2|" linux/ibus/engine.c
    sed -i -E "s|(\"license\",[[:space:]]+)\"[^\"]*\"|\\1\"${e_lic}\"|" linux/ibus/engine.c
    sed -i -E "s|(\"author\",[[:space:]]+)\"[^\"]*\"|\\1\"${e_auth}\"|" linux/ibus/engine.c

    sed -i "s|<id>[^<]*</id>|<id>${e_appstream}</id>|" linux/ibus/gotv.metainfo.xml
    sed -i "s|<developer id=\"[^\"]*\">|<developer id=\"${e_dev}\">|" linux/ibus/gotv.metainfo.xml
    sed -i "s|<project_license>[^<]*</project_license>|<project_license>${e_lic}</project_license>|" linux/ibus/gotv.metainfo.xml
    sed -i "/<developer id=/,/<\/developer>/ s|<name>[^<]*</name>|<name>${e_auth}</name>|" linux/ibus/gotv.metainfo.xml

    sed -i "s|^VERSION ?= .*|VERSION ?= \$(GTV_VERSION)|" Makefile.win
    sed -i "s|^VERSION ?= .*|VERSION ?= \$(GTV_VERSION)-1|" Makefile
    sed -i 's/^\([ \t]*\)version=${1:-.*}/\1version=${1:-'"$ver"'-1}/' "$0"

    if [[ -f packaging/rpm/gotv.spec ]]; then
        sed -i -E "s|^Version:[[:space:]]+.*|Version:        $ver|" packaging/rpm/gotv.spec
        sed -i -E "s|^Release:[[:space:]]+.*|Release:        1%{?dist}|" packaging/rpm/gotv.spec
        sed -i -E "s|^License:[[:space:]]+.*|License:        ${e_lic}|" packaging/rpm/gotv.spec
        sed -i -E "s|^URL:[[:space:]]+.*|URL:            ${e_url}|" packaging/rpm/gotv.spec
    fi
    for pkgb in packaging/aur/gotv-bin/PKGBUILD packaging/aur/gotv-fcitx5-bin/PKGBUILD; do
        [[ -f "$pkgb" ]] && sed -i "s|^# Maintainer: .*|# Maintainer: ${e_pub} <${e_url}>|" "$pkgb"
    done

    # ── macOS ────────────────────────────────────────────────────────────────
    sed -i "/CFBundleIdentifier/,+1 s|<string>[^<]*</string>|<string>${e_mac}</string>|" macos/Info.plist
    sed -i "/TISInputSourceID/,+1 s|<string>[^<]*</string>|<string>${e_mac}</string>|" macos/Info.plist
    sed -i "/CFBundleShortVersionString/,+1 s|<string>[^<]*</string>|<string>$ver</string>|" macos/Info.plist
    sed -i "/CFBundleVersion/,+1 s|<string>[^<]*</string>|<string>$ver</string>|" macos/Info.plist
    sed -i "/NSHumanReadableCopyright/,+1 s|<string>[^<]*</string>|<string>Copyright © 2026 ${e_auth} (${e_lic})</string>|" macos/Info.plist
    sed -i "s|ver = @\"[^\"]*\"|ver = @\"$ver\"|" macos/GoTVInputController.m

    # ── CI / Data / Web / Site ───────────────────────────────────────────────
    sed -i 's/\[ -n "\$VER" \] || VER="[^"]*"/[ -n "$VER" ] || VER="'"$ver"'"/' .github/workflows/build-windows.yml
    for dfile in data/dict-*.txt; do
        [[ -f "$dfile" ]] && sed -i "s|^# dict-tag: v.*|# dict-tag: v$ver|" "$dfile"
    done
    if [[ -f site/index.html ]]; then
        sed -i "s|\"softwareVersion\": \"[^\"]*\"|\"softwareVersion\": \"$ver\"|" site/index.html
        sed -i -E "s|>v[0-9]+\.[0-9]+\.[0-9]+<|>v$ver<|g" site/index.html
        sed -i -E "s|\(v[0-9]+\.[0-9]+\.[0-9]+\)|(v$ver)|g" site/index.html
    fi
    if [[ -f web/package.json ]]; then
        sed -i "s|\"version\": \"[^\"]*\"|\"version\": \"$ver\"|" web/package.json
    fi
    if [[ -f web/package-lock.json ]]; then
        sed -i '1,15 s|"version": "[^"]*"|"version": "'"$ver"'"|' web/package-lock.json
    fi
    if [[ -f web/src/version.ts ]]; then
        printf "export const APP_VERSION = '%s';\n" "$ver" > web/src/version.ts
    fi
    if [[ -f web/scripts/prerender.js ]]; then
        sed -i "s|\"softwareVersion\": \"[^\"]*\"|\"softwareVersion\": \"$ver\"|" web/scripts/prerender.js
    fi
    if [[ -f web/src/components/Navbar.tsx ]]; then
        sed -i -E "s|>v[0-9]+\.[0-9]+\.[0-9]+<|>v$ver<|g" web/src/components/Navbar.tsx
    fi
    if [[ -f web/src/pages/HomePage.tsx ]]; then
        sed -i -E "s|\(v[0-9]+\.[0-9]+\.[0-9]+\)|(v$ver)|g" web/src/pages/HomePage.tsx
    fi

    echo "--- synced all platforms from $PROJECT_CONF (version=$ver, publisher=$pub, license=$lic) ---"
}

# Single writer for every place that carries the release version, so a
# release can no longer ship with half-bumped files. Idempotent.
cmd_bump() {
    local ver="${1:?Usage: $PROG bump X.Y.Z [\"release notes\"]}"
    [[ "$ver" =~ ^[0-9]+\.[0-9]+\.[0-9]+$ ]] || { echo "bump: version must be X.Y.Z, got '$ver'" >&2; exit 1; }
    local notes="${2:-Phát hành $ver.}"
    local today old
    today=$(date +%F)
    old="$(conf_get VERSION "$PROJECT_VERSION")"
    [[ -n "$old" ]] || { echo "bump: cannot read current version from $PROJECT_CONF" >&2; exit 1; }

    sed -i "s|^VERSION=.*|VERSION=$ver|" "$PROJECT_CONF"

    if grep -q "<release version=\"$ver\"" linux/ibus/gotv.metainfo.xml; then
        echo "(metainfo already has $ver, keeping existing entry)"
    else
        local esc_notes
        esc_notes=$(printf '%s' "$notes" | sed -e 's/&/\&amp;/g' -e 's/</\&lt;/g' -e 's/>/\&gt;/g')
        awk -v ver="$ver" -v date="$today" -v notes="$esc_notes" '
            /<releases>/ {
                print
                print "    <release version=\"" ver "\" date=\"" date "\">"
                print "      <description>"
                print "        <p>" notes "</p>"
                print "      </description>"
                print "    </release>"
                next
            }
            1' linux/ibus/gotv.metainfo.xml > linux/ibus/gotv.metainfo.xml.new
        mv linux/ibus/gotv.metainfo.xml.new linux/ibus/gotv.metainfo.xml
    fi

    cmd_sync_meta

    echo "--- bumped $old -> $ver ---"
    echo "--- leftover $old refs (history/tests/examples are fine) ---"
    grep -rnF "$old" --include="*.c" --include="*.h" --include="*.xml" --include="*.yml" \
        --include="*.iss" --include="Makefile*" --include="*.sh" . 2>/dev/null \
        | grep -v "^\./\.git" | grep -v "tests/" | grep -v "metainfo" || true
    echo "--- done (review with: git diff --stat) ---"
}

command="${1:-help}"
case "$command" in
    build)   shift; cmd_build "$@" ;;
    test)    shift; cmd_test "$@" ;;
    vet)     cmd_vet ;;
    clean)   cmd_clean ;;
    install) cmd_install ;;
    install-fcitx5) cmd_install_fcitx5_linux ;;
    uninstall) cmd_uninstall ;;
    uninstall-fcitx5) cmd_uninstall_fcitx5_linux ;;
    package) shift; cmd_package "${1:-}" ;;
    sync-meta) cmd_sync_meta ;;
    bump)    shift; cmd_bump "${1:?Usage: $PROG bump X.Y.Z [\"notes\"]}" "${2:-}" ;;
    doctor)  cmd_doctor ;;
    help|--help|-h) cmd_help ;;
    *) echo "Unknown command '$command'. Usage: $PROG <build|test|vet|clean|install|install-fcitx5|uninstall|uninstall-fcitx5|package|sync-meta|bump|doctor|help>" >&2; exit 1 ;;
esac
