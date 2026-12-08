#!/usr/bin/env bash
# Dựng & ký RPM repository (dnf/yum) được phục vụ tại:
#   https://isthaison.github.io/gotv/rpm/
#
# Cấu trúc sinh ra (trong site/rpm):
#   Packages/<...>.rpm
#   repodata/{repomd.xml,*-primary.xml.gz,...,repomd.xml.asc}
#   RPM-GPG-KEY-gotv
#
# Cách dùng:
#   scripts/build-rpm-repo.sh [X.Y.Z]
#
# Biến môi trường:
#   APT_GPG_PRIVATE_KEY       khóa bí mật (armored), dùng chung với APT — CI
#   APT_GPG_PRIVATE_KEY_FILE  đường dẫn tới khóa bí mật — local
#   RPM_DIR               thư mục chứa sẵn .rpm cần phát hành
#   RPM_WAIT_SECONDS          thời gian chờ asset release (mặc định 900)
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
VERSION="${1:-$(tr -d '[:space:]' < "$ROOT/VERSION")}"
if ! [[ "$VERSION" =~ ^[0-9]+\.[0-9]+\.[0-9]+$ ]]; then
    echo "Phiên bản không hợp lệ: '$VERSION' (cần dạng X.Y.Z)" >&2
    exit 1
fi

REPO_DIR="$ROOT/site/rpm"
PKGDIR="$REPO_DIR/Packages"

need() { command -v "$1" >/dev/null 2>&1 || { echo "Thiếu công cụ: $1" >&2; exit 1; }; }
need rpm
need rpmkeys
need createrepo_c
need curl

tmp="$(mktemp -d "${TMPDIR:-/tmp}/gotv-rpm.XXXXXX")"
trap 'rm -rf -- "$tmp"' EXIT

log() { printf '%s\n' "$*"; }

# --- 1. Thu thập .rpm ------------------------------------------------------
# shellcheck source=scripts/lib-release-assets.sh
source "$ROOT/scripts/lib-release-assets.sh"
if [[ -n "${RPM_DIR:-}" ]]; then
    [[ -d "$RPM_DIR" ]] || { echo "RPM_DIR không tồn tại: $RPM_DIR" >&2; exit 1; }
    cp "$RPM_DIR"/*.x86_64.rpm "$tmp"/
else
    log "⬇️  Tải .rpm của GoTV ${VERSION} từ GitHub Releases…"
    gotv_download_assets "$VERSION" '\.x86_64\.rpm$' "$tmp" 2 "${RPM_WAIT_SECONDS:-900}"
fi

mapfile -t rpms < <(find "$tmp" -maxdepth 1 -name '*.x86_64.rpm' | sort)
[[ "${#rpms[@]}" -ge 1 ]] || { echo "Không tìm thấy gói .rpm nào." >&2; exit 1; }

# --- 2. Ký gói ------------------------------------------------------------
key_file=""
if [[ -n "${APT_GPG_PRIVATE_KEY:-}" ]]; then
    key_file="$tmp/signing-key.asc"
    printf '%s\n' "$APT_GPG_PRIVATE_KEY" > "$key_file"
elif [[ -n "${APT_GPG_PRIVATE_KEY_FILE:-}" ]]; then
    key_file="$APT_GPG_PRIVATE_KEY_FILE"
fi

if [[ -n "$key_file" ]]; then
    need gpg
    export GNUPGHOME="$tmp/gnupg"
    mkdir -p "$GNUPGHOME" "$tmp/rpmdb"
    chmod 700 "$GNUPGHOME"
    gpg --batch --import "$key_file" >/dev/null 2>&1
    fpr="$(gpg --list-secret-keys --with-colons | awk -F: '/^fpr:/{print $10; exit}')"
    [[ -n "$fpr" ]] || { echo "Không tìm thấy khóa bí mật để ký." >&2; exit 1; }
    for rpmfile in "${rpms[@]}"; do
        rpm --addsign --dbpath "$tmp/rpmdb" \
            --define "_gpg_path $GNUPGHOME" \
            --define "_gpg_name $fpr" \
            "$rpmfile" >/dev/null 2>&1
        log "🔏 Ký $(basename "$rpmfile")"
    done
fi

# --- 3. Dọn pool, chỉ giữ đúng bản hiện tại --------------------------------
mkdir -p "$PKGDIR"
find "$PKGDIR" -name '*.rpm' -delete
for rpmfile in "${rpms[@]}"; do
    name="$(rpm -qp --qf '%{NAME}' "$rpmfile" 2>/dev/null)"
    ver="$(rpm -qp --qf '%{VERSION}-%{RELEASE}' "$rpmfile" 2>/dev/null)"
    [[ "$ver" == "${VERSION}-"* ]] || { echo "Gói $rpmfile có Version '$ver', không khớp $VERSION." >&2; exit 1; }
    cp "$rpmfile" "$PKGDIR/"
    log "   • $name $ver"
done

# --- 4. Metadata + chữ ký metadata ----------------------------------------
createrepo_c --quiet --pretty --compatibility "$REPO_DIR"

if [[ -n "$key_file" ]]; then
    gpg --batch --yes --local-user "$fpr" --armor --detach-sign \
        -o "$REPO_DIR/repodata/repomd.xml.asc" "$REPO_DIR/repodata/repomd.xml"
    gpg --armor --export "$fpr" > "$REPO_DIR/RPM-GPG-KEY-gotv"
    log "🔏 Đã ký repomd.xml (khóa ${fpr:0:16}…)"
else
    log "⚠️  Không có khóa ký — repository/gói chưa được ký (chỉ dùng để kiểm tra)."
fi

log "✅ RPM repository tại $REPO_DIR (GoTV $VERSION)"
