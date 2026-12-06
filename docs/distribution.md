# Kênh phân phối & phát hành

Tài liệu này mô tả các kênh cài đặt của GoTV, trạng thái hiện tại và cách phát
hành từng kênh. Mục tiêu: người dùng phổ thông cài được mà không cần build từ
mã nguồn.

## Trạng thái

| Kênh | Lệnh cài | Trạng thái |
|---|---|---|
| GitHub Releases | tải `.exe` / `.pkg` / `.dmg` / `.deb` / `.rpm` | ✅ Đang phát hành |
| Linux one-liner | `curl -fsSL .../install.sh \| bash` | ✅ Đã hoạt động |
| Windows (Winget) | `winget install isthaison.GoTV` | ⏳ PR [#476263](https://github.com/microsoft/winget-pkgs/pull/476263) (0.9.34) chờ moderator duyệt |
| Arch Linux (AUR) | `yay -S gotv-bin` | ⏳ Có PKGBUILD + workflow, chờ đẩy lần đầu |
| Fedora/RHEL (COPR) | `dnf copr enable isthaison/gotv` | ⏳ Có spec + workflow, chờ tạo project COPR |
| macOS (Homebrew) | `brew install --cask isthaison/gotv/gotv` | ✅ Tap đã có (`.pkg` chưa notarize) |
| Flathub / Snap | — | ❌ Không phù hợp (xem cuối) |

## Windows — Winget

Workflow `build-windows.yml` đã tự:

1. sinh manifest từ `packaging/winget/template/` với version + SHA256 thật của
   `gotv-<version>-x64-setup.exe`;
2. gọi `wingetcreate validate` rồi `wingetcreate submit`.

Điều kiện để chạy: thêm secret **`WINGET_TOKEN`** (classic PAT có quyền `public_repo`,
tài khoản đã fork `microsoft/winget-pkgs`) trong **Settings → Secrets and variables →
Actions**. Không có token thì bước submit chỉ cảnh báo và bỏ qua, manifest vẫn được
sinh ra trong workspace.

Trạng thái hiện tại: PR **[#476263](https://github.com/microsoft/winget-pkgs/pull/476263)**
đã được cập nhật lên **0.9.34** (hash đã đối chiếu, schema 1.28) và đang chờ moderator
duyệt. Trước khi PR này merge, workflow sẽ **không** submit bản mới để tránh tạo PR
trùng; sau khi merge, tag tiếp theo sẽ tự thêm version mới.

> Vì sao trước đây không lên Winget: workflow cũ gọi `wingetcreate update
> isthaison.GoTV`, nhưng gói **chưa từng tồn tại** trong `winget-pkgs` nên `update`
> luôn thất bại. Bản mới dùng `submit` nên lần đầu cũng hoạt động.

Đẩy tay (Windows, đã cài `wingetcreate`):

```cmd
packaging\winget\submit-winget.cmd
```

Hoặc chạy workflow **Publish WinGet** trong tab Actions (nhập phiên bản, bỏ trống
để dùng `VERSION`) — tiện khi cần đẩy bản hiện tại mà không tạo tag mới. Workflow
này chỉ validate nếu chưa có `WINGET_TOKEN`.

## Linux — script cài một dòng

`install.sh` ở gốc repo tự nhận `.deb`/`.rpm`, tải asset mới nhất từ GitHub
Releases và cài:

```sh
curl -fsSL https://raw.githubusercontent.com/isthaison/gotv/main/install.sh | bash
# Fcitx5:
curl -fsSL https://raw.githubusercontent.com/isthaison/gotv/main/install.sh | bash -s -- --fcitx5
```

Script đã có trên nhánh `main`, dùng được ngay. `--dry-run` để xem trước gói sẽ cài.

## Arch Linux — AUR

Có sẵn 2 gói nhị phân:

- `packaging/aur/gotv-bin/` — engine IBus + app GTK.
- `packaging/aur/gotv-fcitx5-bin/` — adapter Fcitx5 (tự chuyển `libgotv.so`
  sang `/usr/lib/fcitx5/` vì gói `.deb` đặt trong `/usr/lib/x86_64-linux-gnu`).

Đẩy lần đầu (mỗi gói một repo AUR riêng):

```sh
# Tạo package trên https://aur.archlinux.org/ trước (gotv-bin, gotv-fcitx5-bin)
git clone ssh://aur@aur.archlinux.org/gotv-bin.git
cp packaging/aur/gotv-bin/PKGBUILD packaging/aur/gotv-bin/.SRCINFO gotv-bin/
cd gotv-bin && makepkg --printsrcinfo > .SRCINFO && git add . \
  && git commit -m "Initial import: 0.9.34" && git push
```

Từ các bản sau, workflow `publish-aur.yml` tự cập nhật `pkgver`, URL và SHA256
rồi đẩy lên AUR khi có tag `v*`. Cần secret **`AUR_SSH_PRIVATE_KEY`** (khóa SSH
riêng đã thêm vào tài khoản AUR). Không có secret thì workflow bỏ qua.

## Fedora / RHEL — COPR

Spec: `packaging/rpm/gotv.spec` (build từ source tag, không dùng `alien`).

Tạo project COPR (một lần), sau đó build:

```sh
sudo dnf install copr-cli
# Chọn chroot hiện hành: copr-cli list-chroots
copr-cli create gotv --chroot fedora-43-x86_64 --chroot fedora-44-x86_64
copr-cli buildscm isthaison/gotv --clone-url https://github.com/isthaison/gotv.git \
  --commit v0.9.34 --spec packaging/rpm/gotv.spec
```

Người dùng cài:

```sh
sudo dnf copr enable isthaison/gotv
sudo dnf install gotv
```

Tự động hoá: workflow `publish-copr.yml` build lại mỗi khi có tag `v*`. Cần
secret **`COPR_LOGIN`** và **`COPR_TOKEN`** (lấy ở
<https://copr.fedorainfracloud.org/api/>), cùng các biến tuỳ chọn
`COPR_USERNAME` (mặc định `isthaison`) và `COPR_PROJECT` (mặc định `gotv`).
Không có secret thì workflow chỉ cảnh báo và bỏ qua.

## macOS — Homebrew

Tap: **<https://github.com/isthaison/homebrew-gotv>** (đã tạo). Cask mẫu trong
repo này: `packaging/homebrew/Casks/gotv.rb` (cài từ `.pkg`, uninstall theo
`pkgutil: org.freedesktop.IBus.GoTV`).

Để tự động cập nhật tap mỗi bản:

1. Thêm secret **`HOMEBREW_TAP_TOKEN`** (PAT có quyền push repo tap). Tuỳ chọn:
   biến `HOMEBREW_TAP_REPO` nếu tên repo khác.
2. Workflow `publish-homebrew.yml` sẽ tự tải `.pkg` của bản mới, tính SHA256,
   cập nhật cask và push lên tap.

Người dùng cài:

```sh
brew install --cask isthaison/gotv/gotv
```

Lưu ý: `.pkg` hiện **chưa notarize**, nên macOS có thể cảnh báo
"unidentified developer". Cask có ghi chú mở bằng *Privacy & Security → Open
Anyway*; về lâu dài nên ký + notarize để cài êm hơn.

## Vì sao không có Flathub / Snap?

GoTV là **input method** tích hợp ở tầng hệ thống (IBus/Fcitx5/TSF/IMK). Flatpak
và Snap chạy trong sandbox, không thể đăng ký engine toàn hệ thống hay gõ vào
mọi ứng dụng khác. Vì vậy các kênh này không phù hợp về mặt kiến trúc; nên ưu
tiên `.deb`/`.rpm`/AUR/COPR và bộ cài native.

## Checklist phát hành

1. `./gtv.sh bump X.Y.Z "notes"` → commit, tag `vX.Y.Z`, push tag.
2. CI build & upload asset lên GitHub Releases.
3. Winget: kiểm tra job `Generate WinGet manifests` + `Submit to WinGet...`.
4. AUR: kiểm tra job `Publish AUR` (nếu đã cấu hình secret).
5. Fedora COPR: kiểm tra job `Publish Fedora COPR` (nếu đã cấu hình secret).
6. Homebrew: kiểm tra job `Publish Homebrew Cask` (nếu đã cấu hình secret).
7. Linux: xác nhận `install.sh --dry-run` trỏ đúng asset mới.
8. RPM spec đã được `bump` cập nhật `Version`; COPR build lại theo tag.
