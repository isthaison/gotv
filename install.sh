#!/usr/bin/env bash
# GoTV — cài đặt nhanh cho người dùng Linux (không cần build từ mã nguồn).
#
#   curl -fsSL https://raw.githubusercontent.com/isthaison/gotv/main/install.sh | bash
#
# Tùy chọn:
#   --fcitx5        cài thêm adapter Fcitx5 (mặc định chỉ IBus)
#   --version X.Y.Z cài đúng phiên bản (mặc định: bản mới nhất)
#   --dry-run       chỉ in ra gói sẽ tải, không cài
#   --yes           không hỏi xác nhận
#   --help
set -euo pipefail

REPO="isthaison/gotv"
API="https://api.github.com/repos/${REPO}/releases"

WITH_FCITX5=0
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
  --fcitx5        cài thêm adapter Fcitx5 (mặc định chỉ IBus)
  --version X.Y.Z cài đúng phiên bản (mặc định: bản mới nhất)
  --dry-run       chỉ in ra gói sẽ tải, không cài
  --yes, -y       không hỏi xác nhận
  --help, -h
EOF
}

while [[ $# -gt 0 ]]; do
    case "$1" in
        --fcitx5) WITH_FCITX5=1 ;;
        --dry-run) DRY_RUN=1 ;;
        --yes|-y) ASSUME_YES=1 ;;
        --version) shift; TAG="${1:?--version cần giá trị X.Y.Z}" ;;
        --help|-h) usage; exit 0 ;;
        *) die "Tham số không hợp lệ: $1 (dùng --help)" ;;
    esac
    shift
done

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

# --- chọn trình quản lý gói ---
if need_cmd apt-get && need_cmd dpkg; then
    PKG=deb
elif need_cmd dnf; then
    PKG=rpm
elif need_cmd yum; then
    PKG=rpm
else
    die "Không tìm thấy apt-get/dnf/yum. Hãy tải gói .deb hoặc .rpm thủ công từ https://github.com/${REPO}/releases/latest"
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
log "   • $(basename "$main_url")"
if [[ "$WITH_FCITX5" == 1 ]]; then
    [[ -n "$fcitx_url" ]] || die "Bản $version chưa có gói Fcitx5 cho $machine."
    log "   • $(basename "$fcitx_url")"
fi

if [[ "$DRY_RUN" == 1 ]]; then
    log ""
    log "Chế độ --dry-run: không tải và không cài đặt."
    log "$main_url"
    [[ "$WITH_FCITX5" == 1 ]] && log "$fcitx_url"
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
