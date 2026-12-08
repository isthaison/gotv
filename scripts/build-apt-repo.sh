#!/usr/bin/env bash
# Dựng & ký APT repository được phục vụ tại:
#   https://isthaison.github.io/gotv/apt/
#
# Cấu trúc sinh ra (trong site/apt):
#   pool/main/g/<package>/<package>_<version>_amd64.deb
#   dists/stable/main/binary-amd64/{Packages,Packages.gz}
#   dists/stable/{Release,Release.gpg,InRelease}
#   key.asc, gotv-archive-keyring.gpg
#
# Cách dùng:
#   scripts/build-apt-repo.sh [X.Y.Z]
#
# Biến môi trường:
#   APT_GPG_PRIVATE_KEY       khóa bí mật (armored) — dùng trong CI
#   APT_GPG_PRIVATE_KEY_FILE  đường dẫn tới khóa bí mật (armored) — dùng local
#   APT_DEB_DIR               thư mục chứa sẵn .deb cần phát hành
#   APT_WAIT_SECONDS          thời gian chờ asset release (mặc định 900)
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
VERSION="${1:-$(tr -d '[:space:]' < "$ROOT/VERSION")}"
if ! [[ "$VERSION" =~ ^[0-9]+\.[0-9]+\.[0-9]+$ ]]; then
    echo "Phiên bản không hợp lệ: '$VERSION' (cần dạng X.Y.Z)" >&2
    exit 1
fi

REPO_DIR="$ROOT/site/apt"
POOL="$REPO_DIR/pool/main/g"
DIST="$REPO_DIR/dists/stable"
BIN="$DIST/main/binary-amd64"
SUITE="stable"
COMPONENT="main"
ARCH="amd64"
BASE_URL="https://github.com/isthaison/gotv/releases/download/v${VERSION}"
WAIT_SECONDS="${APT_WAIT_SECONDS:-900}"

need() { command -v "$1" >/dev/null 2>&1 || { echo "Thiếu công cụ: $1" >&2; exit 1; }; }
need dpkg-deb
need dpkg-scanpackages
need apt-ftparchive
need gzip
need curl

tmp="$(mktemp -d "${TMPDIR:-/tmp}/gotv-apt.XXXXXX")"
trap 'rm -rf -- "$tmp"' EXIT

log() { printf '%s\n' "$*"; }

# --- 1. Thu thập .deb ------------------------------------------------------
if [[ -n "${APT_DEB_DIR:-}" ]]; then
    [[ -d "$APT_DEB_DIR" ]] || { echo "APT_DEB_DIR không tồn tại: $APT_DEB_DIR" >&2; exit 1; }
    cp "$APT_DEB_DIR"/*_amd64.deb "$tmp"/
else
    log "⬇️  Tải .deb của GoTV ${VERSION} từ GitHub Releases…"
    deadline=$(( $(date +%s) + WAIT_SECONDS ))
    while :; do
        rm -f "$tmp"/*.deb
        # Cách 1: gh (đã xác thực) — tự khớp mọi revision, ví dụ -1, -2…
        if command -v gh >/dev/null 2>&1 &&
           gh release download "v${VERSION}" --repo isthaison/gotv \
               --dir "$tmp" --pattern '*_amd64.deb' --clobber >/dev/null 2>&1; then
            :
        else
            # Cách 2: URL trực tiếp (bản phát hành hiện dùng revision -1).
            for f in "gotv_${VERSION}-1_amd64.deb" "gotv-fcitx5_${VERSION}-1_amd64.deb"; do
                [[ -f "$tmp/$f" ]] || curl -fsSL --retry 2 -o "$tmp/$f" "$BASE_URL/$f" 2>/dev/null || true
            done
        fi
        count=$(find "$tmp" -maxdepth 1 -name '*_amd64.deb' | wc -l)
        [[ "$count" -ge 2 ]] && break
        if (( $(date +%s) >= deadline )); then
            echo "Hết thời gian chờ asset release v${VERSION} (cần gotv + gotv-fcitx5 .deb)." >&2
            exit 1
        fi
        log "   … asset chưa sẵn sàng, thử lại sau 15s"
        sleep 15
    done
fi

mapfile -t debs < <(find "$tmp" -maxdepth 1 -name '*_amd64.deb' | sort)
[[ "${#debs[@]}" -ge 1 ]] || { echo "Không tìm thấy gói .deb nào." >&2; exit 1; }

# --- 2. Dọn pool, chỉ giữ đúng bản hiện tại --------------------------------
mkdir -p "$POOL" "$BIN"
find "$POOL" -name '*.deb' -delete
for deb in "${debs[@]}"; do
    pkg="$(dpkg-deb -f "$deb" Package)"
    [[ -n "$pkg" ]] || { echo "Không đọc được Package từ $deb" >&2; exit 1; }
    ver="$(dpkg-deb -f "$deb" Version)"
    [[ "$ver" == "${VERSION}-"* ]] || { echo "Gói $deb có Version '$ver', không khớp $VERSION." >&2; exit 1; }
    mkdir -p "$POOL/$pkg"
    cp "$deb" "$POOL/$pkg/"
    log "   • $pkg $ver"
done

# --- 3. Metadata -----------------------------------------------------------
rm -f "$DIST/Release" "$DIST/Release.gpg" "$DIST/InRelease"
(
    cd "$REPO_DIR"
    dpkg-scanpackages --multiversion pool 2>/dev/null > "$BIN/Packages"
)
gzip -9nc "$BIN/Packages" > "$BIN/Packages.gz"

( # Ghi ra ngoài thư mục dist để Release không tự băm chính nó.
    cd "$REPO_DIR"
    apt-ftparchive \
        -o APT::FTPArchive::Release::Origin="GoTV" \
        -o APT::FTPArchive::Release::Label="GoTV" \
        -o APT::FTPArchive::Release::Suite="$SUITE" \
        -o APT::FTPArchive::Release::Codename="$SUITE" \
        -o APT::FTPArchive::Release::Architectures="$ARCH" \
        -o APT::FTPArchive::Release::Components="$COMPONENT" \
        -o APT::FTPArchive::Release::Description="GoTV - bo go tieng Viet cho Linux" \
        release "dists/$SUITE" > "$tmp/Release"
)
cp "$tmp/Release" "$DIST/Release"

# --- 4. Ký ----------------------------------------------------------------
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
    mkdir -p "$GNUPGHOME"
    chmod 700 "$GNUPGHOME"
    gpg --batch --import "$key_file" >/dev/null 2>&1
    fpr="$(gpg --list-secret-keys --with-colons | awk -F: '/^fpr:/{print $10; exit}')"
    [[ -n "$fpr" ]] || { echo "Không tìm thấy khóa bí mật để ký." >&2; exit 1; }
    gpg --batch --yes --local-user "$fpr" --armor --detach-sign -o "$DIST/Release.gpg" "$DIST/Release"
    gpg --batch --yes --local-user "$fpr" --clearsign -o "$DIST/InRelease" "$DIST/Release"
    gpg --armor --export "$fpr" > "$REPO_DIR/key.asc"
    gpg --export "$fpr" > "$REPO_DIR/gotv-archive-keyring.gpg"
    log "🔏 Đã ký Release (khóa ${fpr:0:16}…)"
else
    log "⚠️  Không có khóa ký — repository chưa được ký (chỉ dùng để kiểm tra)."
fi

log "✅ APT repository tại $REPO_DIR (GoTV $VERSION)"
