# Kênh phân phối & phát hành

Tài liệu này mô tả các kênh cài đặt của GoTV, trạng thái hiện tại và cách phát
hành từng kênh. Mục tiêu: người dùng phổ thông cài được mà không cần build từ
mã nguồn.

## Trạng thái

| Kênh | Lệnh cài | Trạng thái |
|---|---|---|
| GitHub Releases | tải `.exe` / `.pkg` / `.dmg` / `.deb` / `.rpm` | ✅ Đang phát hành |
| Linux one-liner | `curl -fsSL .../install.sh \| bash` | ✅ Đã hoạt động |
| Debian/Ubuntu (APT) | `sudo apt install gotv` | ✅ Repository đã ký tại <https://isthaison.github.io/gotv/apt/> |
| Fedora/RHEL/Rocky/Alma (DNF) | `sudo dnf install gotv` | ✅ Repository đã ký tại <https://isthaison.github.io/gotv/rpm/> |
| Windows (Winget) | `winget install isthaison.GoTV` | ✅ Đã duyệt — 0.9.43 (PR [#516748](https://github.com/microsoft/winget-pkgs/pull/516748)), 1.0.4 (PR [#525292](https://github.com/microsoft/winget-pkgs/pull/525292)) |
| Arch Linux (AUR) | `yay -S gotv-bin` | ⏳ Có PKGBUILD + workflow; AUR đang tạm đóng đăng ký |
| Fedora/RHEL (COPR) | `dnf copr enable isthaison/gotv` | ⏳ Tài khoản `isthaison` đã xác minh email; chờ đăng nhập tạo project COPR |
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

Trạng thái hiện tại: **`isthaison.GoTV`** đã chính thức được merge vào `microsoft/winget-pkgs`
qua PR **[#516748](https://github.com/microsoft/winget-pkgs/pull/516748)** (bản **0.9.43**)
và **[#525292](https://github.com/microsoft/winget-pkgs/pull/525292)** (bản **1.0.4**).
Hiện người dùng có thể cài/nâng cấp trực tiếp bằng `winget install isthaison.GoTV`
hoặc `winget upgrade isthaison.GoTV`. Từ bản `1.1.0+`, CI tự động đóng gói cả
`x64` và `arm64` trong cùng một manifest qua job `publish-winget`.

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

## Debian / Ubuntu — APT repository

Repository được ký và phục vụ qua GitHub Pages:
**<https://isthaison.github.io/gotv/apt/>** (`stable`, component `main`, `amd64`).

Người dùng thêm một lần, sau đó cài/cập nhật bằng apt như mọi gói khác:

```sh
sudo install -d -m 0755 /etc/apt/keyrings
curl -fsSL https://isthaison.github.io/gotv/apt/key.asc \
  | sudo gpg --dearmor -o /etc/apt/keyrings/gotv.gpg
echo "deb [signed-by=/etc/apt/keyrings/gotv.gpg] https://isthaison.github.io/gotv/apt stable main" \
  | sudo tee /etc/apt/sources.list.d/gotv.list
sudo apt update && sudo apt install gotv        # hoặc gotv-fcitx5
```

`install.sh --apt-repo` làm đúng các bước trên rồi cài bằng apt.

- Khóa ký: `GoTV APT Repository <isthaison@users.noreply.github.com>`,
  vân tay `DBC7 3081 F80D EE54 536C 9DE7 6D82 1709 4EB0 4C9C`
  (`site/apt/key.asc`, `site/apt/gotv-archive-keyring.gpg`).
- `scripts/build-apt-repo.sh X.Y.Z` tải `.deb` từ GitHub Releases, dựng
  `Packages`/`Release` và ký (`InRelease` + `Release.gpg`).
- Workflow `publish-repos.yml` chạy khi có tag `v*` (hoặc chạy tay), commit
  `site/apt/**` + `site/rpm/**` lên `main` rồi tự upload + deploy GitHub Pages
  (push bằng `GITHUB_TOKEN` không kích hoạt workflow khác, nên không thể dựa vào
  `pages.yml`). Cần secret **`APT_GPG_PRIVATE_KEY`** (khóa bí mật armored, dùng
  chung cho APT và RPM). Không có khóa thì workflow cảnh báo và bỏ qua, không
  phát hành metadata chưa ký.
- Repository chỉ chứa bản mới nhất của `gotv` và `gotv-fcitx5` (pool được dọn
  mỗi lần build), nên `apt upgrade` luôn nhận đúng bản đang phát hành.

Muốn xoay khóa: tạo khóa mới, thay secret `APT_GPG_PRIVATE_KEY`, chạy lại
workflow; người dùng cũ cần tải lại `key.asc` (hoặc cài lại keyring) một lần.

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

> **12/2026:** AUR đang **tạm đóng đăng ký tài khoản mới** toàn hệ thống
> ([thông báo trên aur.archlinux.org/register](https://aur.archlinux.org/register/):
> "Registration on the AUR is paused while we deal with a wave of automated
> account creation"). Không có hàng chờ thủ công; khi AUR mở lại mới đẩy được
> gói. Workflow `publish-aur.yml` đã sẵn sàng, chỉ chờ tài khoản.

## Fedora / RHEL — RPM repository (dnf)

Repository được ký và phục vụ qua GitHub Pages:
**<https://isthaison.github.io/gotv/rpm/>** (`x86_64`). Không cần tài khoản COPR.

```sh
sudo rpm --import https://isthaison.github.io/gotv/rpm/RPM-GPG-KEY-gotv
curl -fsSL https://isthaison.github.io/gotv/rpm/gotv.repo \
  | sudo tee /etc/yum.repos.d/gotv.repo >/dev/null
sudo dnf install gotv        # hoặc gotv-fcitx5
```

Đã kiểm thử: Fedora (dnf5) và AlmaLinux 9 (dnf4) — metadata + gói đều qua kiểm
tra chữ ký (`gpgcheck=1`, `repo_gpgcheck=1`), cài đặt thành công.

- `scripts/build-rpm-repo.sh X.Y.Z` tải `.rpm` từ GitHub Releases, **ký từng
  gói** (`rpm --addsign`), chạy `createrepo_c --compatibility` (gzip + sqlite để
  tương thích cả dnf4/RHEL 8–9) và ký `repodata/repomd.xml` thành `repomd.xml.asc`.
- Khóa ký dùng chung với APT (cùng vân tay ở trên); khóa công khai:
  `site/rpm/RPM-GPG-KEY-gotv`.
- Workflow `publish-repos.yml` dựng cả APT + RPM mỗi bản phát hành.
- Repository chỉ giữ bản mới nhất của `gotv` và `gotv-fcitx5`.

## Fedora / RHEL — COPR (tuỳ chọn)

Spec: `packaging/rpm/gotv.spec` (build từ source tag, không dùng `alien`).

> **12/2026:** tài khoản Fedora `isthaison` (email `is.thaison@gmail.com`) đã
> được tạo và **xác minh email**. Bước còn lại: đăng nhập
> <https://copr.fedorainfracloud.org/> (OIDC qua Fedora Accounts), tạo project
> `gotv`, lấy API token ở <https://copr.fedorainfracloud.org/api/> rồi thêm
> secret `COPR_LOGIN` / `COPR_TOKEN`. Kênh DNF tự host ở trên đã chạy được mà
> không cần bước này.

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
3. Debian/Ubuntu + Fedora/RHEL: job `Publish Package Repositories` dựng lại repo đã ký (APT + RPM) và deploy Pages.
4. Winget: kiểm tra job `Generate WinGet manifests` + `Submit to WinGet...`.
5. AUR: kiểm tra job `Publish AUR` (nếu đã cấu hình secret).
6. Fedora COPR: kiểm tra job `Publish Fedora COPR` (nếu đã cấu hình secret).
7. Homebrew: kiểm tra job `Publish Homebrew Cask` (nếu đã cấu hình secret).
8. Linux: `install.sh --dry-run` trỏ đúng asset mới; `apt update`/`dnf makecache` thấy bản mới.
9. RPM spec đã được `bump` cập nhật `Version`; COPR build lại theo tag.
