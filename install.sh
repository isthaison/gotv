#!/usr/bin/env bash
# GoTV — cài đặt nhanh cho người dùng Linux (không cần build từ mã nguồn).
#
#   curl -fsSL https://raw.githubusercontent.com/isthaison/gotv/main/install.sh | bash
#
# Tùy chọn:
#   --fcitx5        cài thêm adapter Fcitx5 (ép bật, không đợi tự nhận diện)
#   --ibus          chỉ cài IBus (tắt tự nhận diện Fcitx5)
#   --apt-repo      thêm APT repository để tự cập nhật bằng apt (Debian/Ubuntu)
#   --dnf-repo      thêm DNF repository để tự cập nhật bằng dnf (Fedora/RHEL)
#   --version X.Y.Z cài đúng phiên bản (mặc định: bản mới nhất)
#   --dry-run       chỉ in ra gói sẽ tải, không cài
#   --yes           không hỏi xác nhận
#   --help
set -euo pipefail

REPO="isthaison/gotv"
API="https://api.github.com/repos/${REPO}/releases"
APT_REPO="${GOTV_APT_REPO:-https://isthaison.github.io/gotv/apt}"
RPM_REPO="${GOTV_RPM_REPO:-https://isthaison.github.io/gotv/rpm}"

WITH_FCITX5=0
FCITX5_EXPLICIT=0
FCITX5_AUTO=0
FORCE_IBUS=0
IM_DETECT_REASON=""
USE_APT_REPO=0
USE_DNF_REPO=0
DRY_RUN=0
ASSUME_YES=0
TAG="latest"

log()  { printf '%s\n' "$*"; }
warn() { printf '⚠️  %s\n' "$*" >&2; }
die()  { printf '❌ %s\n' "$*" >&2; exit 1; }

usage() {
    cat <<'EOF'
GoTV — cài đặt nhanh cho Linux (không cần build từ mã nguồn).

  curl -fsSL https://raw.githubusercontent.com/isthaison/gotv/main/install.sh | bash

Tùy chọn:
  --fcitx5        cài thêm adapter Fcitx5 (ép bật, không đợi tự nhận diện)
  --ibus          chỉ cài IBus (tắt tự nhận diện Fcitx5)
  --apt-repo      thêm APT repository để tự cập nhật bằng apt (Debian/Ubuntu)
  --dnf-repo      thêm DNF repository để tự cập nhật bằng dnf (Fedora/RHEL)
  --version X.Y.Z cài đúng phiên bản (mặc định: bản mới nhất)
  --dry-run       chỉ in ra gói sẽ tải, không cài
  --yes, -y       không hỏi xác nhận
  --help, -h
EOF
}

while [[ $# -gt 0 ]]; do
    case "$1" in
        --fcitx5) WITH_FCITX5=1; FCITX5_EXPLICIT=1 ;;
        --ibus) FORCE_IBUS=1 ;;
        --apt-repo) USE_APT_REPO=1 ;;
        --dnf-repo) USE_DNF_REPO=1 ;;
        --dry-run) DRY_RUN=1 ;;
        --yes|-y) ASSUME_YES=1 ;;
        --version) shift; TAG="${1:?--version cần giá trị X.Y.Z}" ;;
        --help|-h) usage; exit 0 ;;
        *) die "Tham số không hợp lệ: $1 (dùng --help)" ;;
    esac
    shift
done

if [[ "$FCITX5_EXPLICIT" == 1 && "$FORCE_IBUS" == 1 ]]; then
    die "Chỉ chọn một trong --fcitx5 hoặc --ibus."
fi

need_cmd() { command -v "$1" >/dev/null 2>&1; }

fetch() {
    if need_cmd curl; then curl -fsSL "$1"
    elif need_cmd wget; then wget -qO- "$1"
    else die "Cần curl hoặc wget để tải gói cài đặt."
    fi
}

# --- kiến trúc ---
machine="$(uname -m)"
case "$machine" in
    x86_64|amd64) DEB_ARCH=amd64; RPM_ARCH=x86_64 ;;
    aarch64|arm64) DEB_ARCH=arm64; RPM_ARCH=aarch64 ;;
    *) die "Kiến trúc chưa được hỗ trợ: $machine (hiện hỗ trợ x86_64/amd64 và aarch64/arm64)." ;;
esac

# --- tự động nhận diện bộ khung gõ (IBus / Fcitx5) ---
detect_im_framework() {
    local im_env="${XMODIFIERS:-} ${GTK_IM_MODULE:-} ${QT_IM_MODULE:-} ${QT_IM_MODULES:-}"
    local desktop="${XDG_CURRENT_DESKTOP:-} ${XDG_SESSION_DESKTOP:-}"

    if [[ "$im_env" == *fcitx* ]]; then
        IM_DETECT_REASON="biến môi trường IM (fcitx)"
        return 0
    fi
    if need_cmd pgrep && pgrep -x fcitx5 >/dev/null 2>&1; then
        IM_DETECT_REASON="tiến trình fcitx5 đang chạy"
        return 0
    fi
    if need_cmd fcitx5-remote && fcitx5-remote --check >/dev/null 2>&1; then
        IM_DETECT_REASON="fcitx5-remote đang hoạt động"
        return 0
    fi
    if need_cmd fcitx5 && { ! need_cmd pgrep || ! pgrep -x ibus-daemon >/dev/null 2>&1; }; then
        if [[ "$desktop" =~ (KDE|Hyprland|Sway|LXQt|Plasma) ]] || ! need_cmd ibus-daemon; then
            IM_DETECT_REASON="đã cài fcitx5 (${desktop:-session})"
            return 0
        fi
    fi
    return 1
}

if [[ "$FCITX5_EXPLICIT" != 1 && "$FORCE_IBUS" != 1 ]]; then
    if detect_im_framework; then
        WITH_FCITX5=1
        FCITX5_AUTO=1
    fi
fi

# --- chọn trình quản lý gói ---
if need_cmd apt-get && need_cmd dpkg; then
    PKG=deb
elif need_cmd dnf; then
    PKG=rpm
elif need_cmd yum; then
    PKG=rpm
elif need_cmd pacman; then
    die "Arch Linux chưa hỗ trợ cài tự động qua script này. Dùng AUR (gotv-bin / gotv-fcitx5-bin) hoặc xem https://github.com/${REPO}/blob/main/docs/distribution.md"
else
    die "Không tìm thấy apt-get/dnf/yum. Hãy tải gói .deb hoặc .rpm thủ công từ https://github.com/${REPO}/releases/latest"
fi

if [[ "$USE_APT_REPO" == 1 && "$USE_DNF_REPO" == 1 ]]; then
    die "Chọn một trong --apt-repo hoặc --dnf-repo."
fi
if [[ "$USE_APT_REPO" == 1 ]]; then
    [[ "$PKG" == deb ]] || die "--apt-repo chỉ dùng cho Debian/Ubuntu (apt-get)."
    [[ "$DEB_ARCH" == amd64 ]] || die "APT repository hiện chỉ có gói amd64; hãy cài trực tiếp không kèm --apt-repo."
    [[ "$TAG" == latest ]] || die "--apt-repo luôn cài bản mới nhất từ repository; bỏ --version."
fi
if [[ "$USE_DNF_REPO" == 1 ]]; then
    [[ "$PKG" == rpm ]] || die "--dnf-repo chỉ dùng cho Fedora/RHEL (dnf)."
    need_cmd dnf || die "--dnf-repo cần dnf (Fedora/RHEL/CentOS Stream)."
    [[ "$RPM_ARCH" == x86_64 ]] || die "DNF repository hiện chỉ có gói x86_64; hãy cài trực tiếp không kèm --dnf-repo."
    [[ "$TAG" == latest ]] || die "--dnf-repo luôn cài bản mới nhất từ repository; bỏ --version."
fi

# --- lấy metadata release ---
if [[ "$TAG" == "latest" ]]; then
    log "🔎 Đang kiểm tra bản phát hành GoTV mới nhất…"
    release_url="${API}/latest"
else
    log "🔎 Đang kiểm tra bản phát hành GoTV ${TAG#v}…"
    [[ "$TAG" == v* ]] || TAG="v$TAG"
    release_url="${API}/tags/${TAG}"
fi

json="$(fetch "$release_url")" || die "Không tải được thông tin release từ GitHub (kiểm tra mạng)."

resolved_tag="$(printf '%s' "$json" | grep -m1 '"tag_name"' | sed -E 's/.*"tag_name"[[:space:]]*:[[:space:]]*"([^"]+)".*/\1/')"
[[ -n "$resolved_tag" ]] || die "Không đọc được tag phiên bản từ GitHub."
version="${resolved_tag#v}"

urls="$(printf '%s' "$json" | grep -oE 'https://[^"]+/releases/download/[^"]+' || true)"

pick() { printf '%s\n' "$urls" | grep -E "$1" | head -n1 || true; }

if [[ "$PKG" == deb ]]; then
    main_url="$(pick "/gotv_[0-9][^\"]*_${DEB_ARCH}\.deb$")"
    fcitx_url="$(pick "/gotv-fcitx5_[0-9][^\"]*_${DEB_ARCH}\.deb$")"
else
    main_url="$(pick "/gotv-[0-9][^\"]*\.${RPM_ARCH}\.rpm$")"
    fcitx_url="$(pick "/gotv-fcitx5-[0-9][^\"]*\.${RPM_ARCH}\.rpm$")"
fi

[[ -n "$main_url" ]] || die "Không tìm thấy gói $PKG cho $machine trong bản $version."

log "📦 GoTV $version ($PKG, $machine)"
if [[ "$FCITX5_AUTO" == 1 ]]; then
    log "🔍 Tự nhận diện môi trường Fcitx5: ${IM_DETECT_REASON}"
elif [[ "$FORCE_IBUS" == 1 ]]; then
    log "🔍 Chế độ chỉ IBus (--ibus)"
fi
log "   • $(basename "$main_url")"
if [[ "$WITH_FCITX5" == 1 ]]; then
    if [[ -n "$fcitx_url" ]]; then
        log "   • $(basename "$fcitx_url")"
    elif [[ "$FCITX5_AUTO" == 1 ]]; then
        warn "Bản $version chưa có gói Fcitx5 cho $machine — sẽ chỉ cài gói IBus."
        WITH_FCITX5=0
    else
        die "Bản $version chưa có gói Fcitx5 cho $machine."
    fi
fi

if [[ "$DRY_RUN" == 1 ]]; then
    log ""
    log "Chế độ --dry-run: không tải và không cài đặt."
    if [[ "$USE_APT_REPO" == 1 ]]; then
        log "  1. curl -fsSL ${APT_REPO}/key.asc | sudo gpg --dearmor -o /etc/apt/keyrings/gotv.gpg"
        log "  2. echo \"deb [signed-by=/etc/apt/keyrings/gotv.gpg] ${APT_REPO} stable main\" | sudo tee /etc/apt/sources.list.d/gotv.list"
        log "  3. sudo apt-get update"
        if [[ "$WITH_FCITX5" == 1 ]]; then
            log "  4. sudo apt-get install -y gotv gotv-fcitx5"
        else
            log "  4. sudo apt-get install -y gotv"
        fi
    elif [[ "$USE_DNF_REPO" == 1 ]]; then
        log "  1. sudo rpm --import ${RPM_REPO}/RPM-GPG-KEY-gotv"
        log "  2. curl -fsSL ${RPM_REPO}/gotv.repo | sudo tee /etc/yum.repos.d/gotv.repo"
        if [[ "$WITH_FCITX5" == 1 ]]; then
            log "  3. sudo dnf install -y gotv gotv-fcitx5"
        else
            log "  3. sudo dnf install -y gotv"
        fi
    else
        log "$main_url"
        [[ "$WITH_FCITX5" == 1 ]] && log "$fcitx_url"
    fi
    exit 0
fi

if [[ "$ASSUME_YES" != 1 && -t 0 ]]; then
    printf 'Tiếp tục cài đặt? [Y/n] '
    read -r answer
    case "${answer:-Y}" in
        y|Y|yes|YES) ;;
        *) log "Đã hủy."; exit 0 ;;
    esac
fi

SUDO=""
if [[ "${EUID:-$(id -u)}" -ne 0 ]]; then
    need_cmd sudo || die "Cần quyền root. Hãy chạy lại bằng sudo hoặc cài sudo."
    SUDO="sudo"
fi

tmpdir="$(mktemp -d "${TMPDIR:-/tmp}/gotv-install.XXXXXX")"
trap 'rm -rf -- "$tmpdir"' EXIT

download() {
    local url="$1" dest="$2"
    log "⬇️  Đang tải $(basename "$url")…"
    if need_cmd curl; then curl -fL --progress-bar -o "$dest" "$url"
    else wget -q --show-progress -O "$dest" "$url"
    fi
}

finish_install() {
    # Làm mới IBus cho phiên desktop hiện tại (bỏ qua nếu không có).
    if need_cmd ibus && [[ -n "${DISPLAY:-}${WAYLAND_DISPLAY:-}" ]]; then
        ibus restart >/dev/null 2>&1 || warn "Chưa restart được IBus — chạy tay: ibus restart"
    fi
    if [[ "$WITH_FCITX5" == 1 ]] && need_cmd fcitx5-remote; then
        fcitx5-remote -r >/dev/null 2>&1 || true
    fi

    log ""
    log "✅ Đã cài GoTV $version."
    log ""
    if [[ "$WITH_FCITX5" == 1 ]]; then
        log "Bước tiếp theo (Fcitx5):"
        log "  1. Mở Fcitx5 Configuration → Input Method → + → thêm GoTV"
        log "  2. Chuyển bộ gõ bằng Ctrl+Space (hoặc phím tắt Fcitx5 của bạn)"
    else
        log "Bước tiếp theo (IBus/GNOME):"
        log "  1. Chạy: gotv        ← mở thiết lập và tự thêm GoTV vào Input Sources"
        log "  2. Hoặc: Settings → Keyboard → Input Sources → + → Vietnamese → GoTV"
        log "  3. Chuyển bộ gõ bằng Super+Space"
    fi
    log ""
    log "Gặp trục trặc? Chạy: gotv --cli   hoặc xem https://github.com/${REPO}/issues"
}

if [[ "$USE_APT_REPO" == 1 ]]; then
    keyring="/etc/apt/keyrings/gotv.gpg"
    sources="/etc/apt/sources.list.d/gotv.list"
    log "🔑 Đang thêm khóa ký GoTV…"
    keyfile="$tmpdir/gotv-key.asc"
    if need_cmd curl; then curl -fsSL -o "$keyfile" "${APT_REPO}/key.asc"
    elif need_cmd wget; then wget -qO "$keyfile" "${APT_REPO}/key.asc"
    else die "Cần curl hoặc wget để tải khóa ký."
    fi
    if ! need_cmd gpg; then
        log "   Cài gnupg để nhập khóa…"
        $SUDO apt-get install -y gnupg
    fi
    $SUDO install -d -m 0755 /etc/apt/keyrings
    $SUDO gpg --batch --yes --dearmor -o "$keyring" "$keyfile"
    printf 'deb [signed-by=%s] %s stable main\n' "$keyring" "$APT_REPO" \
        | $SUDO tee "$sources" >/dev/null

    log "📥 Đang cập nhật danh mục gói…"
    $SUDO apt-get update

    pkgs=(gotv)
    [[ "$WITH_FCITX5" == 1 ]] && pkgs+=(gotv-fcitx5)
    log "🔧 Đang cài đặt (có thể hỏi mật khẩu sudo)…"
    $SUDO apt-get install -y "${pkgs[@]}"
    finish_install
    exit 0
fi

if [[ "$USE_DNF_REPO" == 1 ]]; then
    log "🔑 Đang thêm khóa ký GoTV…"
    $SUDO rpm --import "${RPM_REPO}/RPM-GPG-KEY-gotv"
    repofile="$tmpdir/gotv.repo"
    if need_cmd curl; then curl -fsSL -o "$repofile" "${RPM_REPO}/gotv.repo"
    else wget -qO "$repofile" "${RPM_REPO}/gotv.repo"
    fi
    $SUDO install -m 0644 "$repofile" /etc/yum.repos.d/gotv.repo

    pkgs=(gotv)
    [[ "$WITH_FCITX5" == 1 ]] && pkgs+=(gotv-fcitx5)
    log "🔧 Đang cài đặt (có thể hỏi mật khẩu sudo)…"
    $SUDO dnf install -y "${pkgs[@]}"
    finish_install
    exit 0
fi

main_file="$tmpdir/$(basename "$main_url")"
download "$main_url" "$main_file"

install_files=("$main_file")
if [[ "$WITH_FCITX5" == 1 ]]; then
    fcitx_file="$tmpdir/$(basename "$fcitx_url")"
    download "$fcitx_url" "$fcitx_file"
    install_files+=("$fcitx_file")
fi

log "🔧 Đang cài đặt (có thể hỏi mật khẩu sudo)…"
if [[ "$PKG" == deb ]]; then
    $SUDO apt-get install -y "${install_files[@]}"
elif need_cmd dnf; then
    $SUDO dnf install -y "${install_files[@]}"
else
    $SUDO yum install -y "${install_files[@]}"
fi

finish_install
