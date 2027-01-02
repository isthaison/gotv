<p align="center">
  <a href="https://isthaison.github.io/gotv/">
    <img src="site/logo.png" alt="GoTV Logo" width="100" height="100" />
  </a>
</p>

<h1 align="center">GoTV — Bộ gõ tiếng Việt Telex/VNI</h1>

<p align="center">
  <strong>Bộ gõ tiếng Việt mã nguồn mở thế hệ mới cho Linux, Windows & macOS</strong><br>
  Lõi C thuần tốc độ cao • Không gạch chân phiền toái • Gợi ý từ điển & Macro Emoji offline
</p>

<p align="center">
  <a href="https://github.com/isthaison/gotv/actions/workflows/build-linux.yml"><img src="https://github.com/isthaison/gotv/actions/workflows/build-linux.yml/badge.svg" alt="Build Linux" /></a>
  <a href="https://github.com/isthaison/gotv/actions/workflows/build-windows.yml"><img src="https://github.com/isthaison/gotv/actions/workflows/build-windows.yml/badge.svg" alt="Build Windows" /></a>
  <a href="https://github.com/isthaison/gotv/actions/workflows/build-macos.yml"><img src="https://github.com/isthaison/gotv/actions/workflows/build-macos.yml/badge.svg" alt="Build macOS" /></a>
  <a href="https://github.com/isthaison/gotv/releases/latest"><img src="https://img.shields.io/github/v/release/isthaison/gotv" alt="Release" /></a>
  <a href="https://github.com/isthaison/gotv/stargazers"><img src="https://img.shields.io/github/stars/isthaison/gotv?style=flat&logo=github&color=e53935" alt="GitHub Stars" /></a>
  <a href="LICENSE"><img src="https://img.shields.io/badge/License-MIT-yellow.svg" alt="License: MIT" /></a>
</p>

<p align="center">
  🌐 Trang chủ &amp; Tài liệu: <a href="https://isthaison.github.io/gotv/"><strong>isthaison.github.io/gotv</strong></a> ·
  📦 Tải bản mới nhất: <a href="https://github.com/isthaison/gotv/releases/latest"><strong>Releases</strong></a> ·
  ⭐ Nếu thấy hữu ích, hãy <a href="https://github.com/isthaison/gotv"><strong>Star repo</strong></a> để ủng hộ dự án!
</p>

---

Từ phiên bản 0.9.0, dự án của **isthaison** đổi tên từ GoTiengViet thành **GoTV**
để tránh nhầm với phần mềm GoTiengViet của Trần Kỳ Nam. Hai dự án độc lập.
Xem [hướng dẫn chuyển đổi](docs/rename-gotv.md) cho người đang dùng bản cũ.

Bộ gõ tiếng Việt mã nguồn mở: một **lõi gõ duy nhất viết bằng C** (không Go, không CGO, không runtime ngoài),
chạy trên cả ba hệ điều hành qua adapter native của từng nền tảng —
[IBus](https://github.com/ibus/ibus) và Fcitx5 trên Linux, [TSF Text Service](https://learn.microsoft.com/en-us/windows/win32/tsf/text-services-framework) trên Windows,
[InputMethodKit](https://developer.apple.com/documentation/inputmethodkit) trên macOS.

> **English:** GoTV is a free, open-source **Vietnamese input method (Telex & VNI)** for
> Linux (IBus and Fcitx5), Windows 10/11 (TSF) and macOS (InputMethodKit) — built on a lightweight,
> standalone C core with offline spellcheck, text macros/emoji expansions and an offline dictionary
> (word suggestions + typo corrections, auto-updated from GitHub).

```text
$ build/gotv-demo --transform telex duocjwd
được
```

## Tính năng

- **Một thuật toán chung** cho Telex và VNI — chỉ khác bảng ánh xạ phím; kiểu đặt dấu hiện đại (`hòa`) hoặc truyền thống (`hoà`).
- **Gõ mượt mà, không gạch đỏ làm phiền**: Giao diện phẳng sạch sẽ trên cả Linux, Windows và macOS; loại bỏ hoàn toàn cảnh báo gõ sai âm tiết hay gạch chân đỏ để người dùng thoải mái gõ xen kẽ tiếng Việt, tiếng Anh và viết mã code.
- **macOS chuẩn Native IMK**: tuân thủ 100% kiến trúc Apple InputMethodKit, không cần cấp quyền Accessibility; gõ trơn tru không gạch chân trên mọi Terminal (Ghostty, iTerm2, Kitty...) và GUI app; có menu trạng thái thanh tác vụ và bảng ứng viên gợi ý.
- **Gợi ý từ điển ngoại tuyến**: hoàn thành tiền tố theo bộ từ điển tiếng Việt chính quy (~6.700 từ chuẩn mực theo quy chuẩn của Viện Ngôn ngữ học, Bộ GD&ĐT và chuẩn quốc tế Hunspell vi_VN) kết hợp từ điển tự học riêng của bạn, hoạt động offline 100%.
- **Từ điển riêng theo từng ứng dụng (Per-App Dictionaries)**: tự động chuyển bộ từ điển gợi ý (`Tiếng Việt`, `English`, `C/C++`, `C# (.NET)`, `T-SQL`) theo từng cửa sổ đang gõ — ví dụ bật từ điển lập trình trong IDE/Terminal và giữ tiếng Việt thuần khi chat hoặc soạn thảo văn bản.
- **Giao diện Tối/Sáng & Song ngữ Việt/Anh (Dark/Light Theme & Bilingual UI)**: cài đặt giao diện hiện đại đồng bộ trên Windows, Linux và macOS, hỗ trợ chuyển nhanh chế độ Tối/Sáng và ngôn ngữ Tiếng Việt / English.
- **Macro/emoji bằng file text**: tự thêm `cty=Công ty TNHH` (gõ `cty` rồi nhấn **Tab** để bung (macro/emoji đều cần Tab), phím Space giữ nguyên chữ), `:smile:`→😊, `(y)`→👍. Có sẵn cửa sổ quản lý trực quan trên cả Windows, Linux và macOS.
- **Nhẹ, riêng tư**: lõi C thuần + glib; không runtime nặng nề, không gửi dữ liệu phím đi đâu, mọi gợi ý chạy offline trên máy.
- **Tự cập nhật**: kiểm tra release GitHub định kỳ, nâng cấp đè giữ nguyên cấu hình cá nhân.

## Giao diện thực tế

| Windows (TSF · Native) | Linux (IBus · GTK+ 3.0) |
|---|---|
| ![Giao diện GoTV trên Windows](site/showcase-windows.png) | ![Giao diện GoTV trên Linux](site/showcase-linux.png) |

## Trạng thái nền tảng

| Nền tảng | Cách gõ | Trạng thái |
|---|---|---|
| Linux (Ubuntu/GNOME) | IBus engine + app khay (indicator) | ✅ Ổn định — `.deb` ở [Releases](https://github.com/isthaison/gotv/releases/latest) |
| Linux (Fcitx5) | Native Fcitx5 addon | ✅ Telex/VNI, Tab macro/emoji — từ GoTV 0.9.32 có gói `gotv-fcitx5` riêng |
| Windows 10/11 | TSF Text Service + app khay | ✅ Ổn định — `gotv-*-x64-setup.exe` ở [Releases](https://github.com/isthaison/gotv/releases/latest) |
| macOS (Apple Silicon & Intel) | InputMethodKit `.app` (Native IMK) | ✅ Ổn định — `gotv-*-macos.pkg` / `.dmg` ở [Releases](https://github.com/isthaison/gotv/releases/latest) |

## Cài đặt nhanh (người dùng)

Không cần biết lập trình — chọn đúng hệ điều hành và làm theo 1 bước cài + 1 bước bật bộ gõ.

**Windows 10/11** — tải `gotv-<version>-x64-setup.exe` ở
[Releases](https://github.com/isthaison/gotv/releases/latest), nhấp đúp để cài
(per-user, không bắt buộc quyền admin). Sau đó đăng xuất/đăng nhập lại →
**Settings → Time & Language → Language → Add a keyboard → GoTV**, chuyển bằng `Win+Space`.

Hoặc cài nhanh bằng Winget:

```powershell
winget install isthaison.GoTV
```

**macOS** — tải `gotv-<version>-macos.pkg` (hoặc `.dmg`) ở
[Releases](https://github.com/isthaison/gotv/releases/latest), nhấp đúp để cài.
Đăng xuất/đăng nhập lại → **System Settings → Keyboard → Input Sources → + → Vietnamese → GoTV**.

Hoặc dùng Homebrew:

```sh
brew install --cask isthaison/gotv/gotv
```

> Bản macOS chưa notarize; nếu bị chặn, mở **System Settings → Privacy & Security**
> và bấm **Open Anyway**.

**Linux (Ubuntu/Debian/Fedora)** — cài một dòng (tự chọn `.deb`/`.rpm`, bản mới nhất):

```sh
curl -fsSL https://raw.githubusercontent.com/isthaison/gotv/main/install.sh | bash
```

Muốn dùng Fcitx5 thì thêm `--fcitx5`:

```sh
curl -fsSL https://raw.githubusercontent.com/isthaison/gotv/main/install.sh | bash -s -- --fcitx5
```

**Ubuntu / Debian (APT repository, tự cập nhật bằng `apt upgrade`):**

```sh
sudo install -d -m 0755 /etc/apt/keyrings
curl -fsSL https://isthaison.github.io/gotv/apt/key.asc \
  | sudo gpg --dearmor -o /etc/apt/keyrings/gotv.gpg
echo "deb [signed-by=/etc/apt/keyrings/gotv.gpg] https://isthaison.github.io/gotv/apt stable main" \
  | sudo tee /etc/apt/sources.list.d/gotv.list
sudo apt update && sudo apt install gotv
```

Hoặc để `install.sh` tự thêm repository: thêm `--apt-repo` vào lệnh một dòng ở trên.
Chi tiết & gói Fcitx5: <https://isthaison.github.io/gotv/apt/>.

**Fedora / RHEL / Rocky / AlmaLinux (DNF repository, tự cập nhật bằng `dnf upgrade`):**

```sh
sudo rpm --import https://isthaison.github.io/gotv/rpm/RPM-GPG-KEY-gotv
curl -fsSL https://isthaison.github.io/gotv/rpm/gotv.repo | sudo tee /etc/yum.repos.d/gotv.repo >/dev/null
sudo dnf install gotv
```

Chi tiết & gói Fcitx5: <https://isthaison.github.io/gotv/rpm/>. Hoặc dùng
`install.sh --dnf-repo` để tự thêm repository.

Hoặc tải tay `.deb`/`.rpm` ở [Releases](https://github.com/isthaison/gotv/releases/latest) rồi
`sudo apt install ./gotv_*.deb` / `sudo dnf install ./gotv-*.rpm`.

Sau khi cài, mở **GoTV** (menu ứng dụng hoặc chạy `gotv`) — ứng dụng tự thêm GoTV vào
Input Sources và bật biểu tượng khay. Nếu chưa thấy: **Settings → Keyboard → Input Sources
→ + → Vietnamese → GoTV**, rồi chuyển bằng `Super+Space`.

> Gặp lỗi? Chạy `./gtv.sh doctor` (bản mã nguồn) hoặc `gotv --cli` để kiểm tra nhanh.

Các kênh khác: Homebrew tap đã có (lệnh ở trên); APT (Debian/Ubuntu) và DNF
(Fedora/RHEL) repository đã hoạt động; AUR cho Arch đang chờ AUR mở lại đăng ký —
xem [docs/distribution.md](docs/distribution.md).

## Build từ mã nguồn (dành cho lập trình viên)

**Linux** (Ubuntu/GNOME):

```sh
sudo apt install build-essential pkg-config libibus-1.0-dev libgtk-3-dev \
  libayatana-appindicator3-dev librsvg2-bin
./gtv.sh build
sudo ./gtv.sh install
```

Rồi vào **Settings → Keyboard → Input Sources** thêm **GoTV**
(một nguồn duy nhất; chuyển Telex/VNI trong app indicator hoặc Setup),
chuyển bằng `Super+Space`. Chi tiết: [docs/dev.md](docs/dev.md).

**Linux (Fcitx5)**: build thêm adapter rồi cài:

```sh
make fcitx5
sudo ./gtv.sh install
```

Sau đó mở Fcitx5 Configuration → **Input Method** → **+** → thêm **GoTV**;
nếu Fcitx5 đang chạy, chạy `fcitx5-remote -r` hoặc đăng xuất/đăng nhập lại.
Chi tiết: [docs/dev.md](docs/dev.md).

**Windows 10/11**: build trong MSYS2 MinGW 64-bit rồi chạy `gtv build`, `gtv install`
(hoặc `.\gtv.cmd`). Chi tiết: [docs/windows.md](docs/windows.md).

**macOS**: `./gtv.sh build` rồi `./gtv.sh install` (app vào `~/Library/Input Methods`).
Chi tiết: [docs/macos.md](docs/macos.md).

## Quy tắc gõ (Telex/VNI)

| Thao tác | Telex | VNI |
|---|---|---|
| Sắc, huyền, hỏi, ngã, nặng | `s f r x j` | `1 2 3 4 5` |
| Mũ (`â ê ô`) | lặp nguyên âm (`aa`) | `6` |
| Móc/trăng (`ơ ư`, `ă`) | `w` | `7` / `8` |
| Gạch chữ `đ` | `dd` | `9` |
| Xóa dấu thanh | `z` | `0` |
| Chữ thô (không dấu) | gõ lặp (`ass` → `as`) | gõ lặp tương tự |

Ví dụ: `bawst` → `bắt`, `duocjwd` → `được`, `hoaf` → `hoà`/`hòa` (tùy kiểu đặt dấu).

## Tổng quan kỹ thuật

| Tiêu chí | GoTV |
|---|---|
| Kiểu gõ hỗ trợ | Telex & VNI (bảng quy tắc chung, hỗ trợ kiểu dấu mới/cũ) |
| Đa nền tảng | Linux (IBus/Fcitx5), Windows 10/11 (TSF), macOS (Native IMK) |
| Trải nghiệm gõ | Không gạch đỏ gây phân tâm, phù hợp cả gõ văn bản và lập trình |
| Gợi ý & Macro | Gợi ý từ điển chính quy và macro/emoji hoàn toàn offline |
| Giấy phép | Mã nguồn mở (MIT License) |

## Tài liệu

- [Cấu hình & macro/emoji/từ điển](docs/config.md) · [Bản Windows](docs/windows.md) ·
  [Bản macOS](docs/macos.md) · [Phát triển & đóng gói](docs/dev.md) ·
  [Đối chiếu tính năng theo nền tảng](docs/parity.md) ·
  [Trang chủ](https://isthaison.github.io/gotv/)

## Lệnh thường dùng

```sh
build/gotv-demo --transform telex duocjwd   # thử thuật toán
build/gotv-demo --suggest thong            # hoàn thành tiền tố (offline)
build/gotv-demo --correct kông            # sửa lỗi (offline)
ibus-setup-gotv            # GUI Linux (tự bật tray nền)
ibus-setup-gotv --tray     # chỉ indicator
ibus-setup-gotv --cli      # terminal
./gtv.sh doctor                            # kiểm tra cài đặt + gợi ý sửa
./install.sh --dry-run                     # xem gói Linux sẽ cài (không cài)
./gtv.sh build | test | vet | install | uninstall | package | bump | doctor | help
# Windows (MSYS2 MinGW hoặc cmd):  gtv build | test | install | uninstall | package
# macOS: ./gtv.sh build | test | install | uninstall | package  (app vào ~/Library/Input Methods)
```

## Xử lý sự cố

- **Không thấy GoTV trong Input Sources (Linux):** `ibus restart`, đăng xuất/đăng nhập lại,
  kiểm tra `/usr/share/ibus/component/gotv.xml`.
- **Không thấy GoTV trong Fcitx5:** kiểm tra gói `gotv-fcitx5` đã cài, rồi chạy
  `fcitx5-remote -r`; nếu build từ source, build addon bằng `make fcitx5` trước khi cài.
- **Gõ không ra dấu (Linux):** đang ở engine `gotv`? Kiểm tra `Super+Space` và
  `method` trong `~/.config/gotv/config`.
- **Không thấy GoTV sau khi cài (Windows):** đăng xuất/đăng nhập lại;
  Settings → Time & Language → Language → Options → Add a keyboard → GoTV.
- **Không thấy GoTV sau khi cài (macOS):** đăng xuất/đăng nhập lại (hoặc chạy `killall -9 GoTV` trong Terminal);
  System Settings → Keyboard → Text Input → Edit → Bấm (+) → Vietnamese → GoTV.
- **Crash (Linux):** xem `~/.cache/gotv/crash.log`, báo kèm phiên bản và log liên quan.
- **Updater (Windows):** xem `%LOCALAPPDATA%\gotv\update.log`.

## Đóng góp & Cộng đồng (Community & Contributing)

Dự án phát triển hoàn toàn vì cộng đồng và rất trân trọng mọi sự chung tay:
- Xem **[Hướng dẫn đóng góp (CONTRIBUTING.md)](CONTRIBUTING.md)** để biết cách gửi báo cáo lỗi, đóng góp từ điển, macro hoặc mã nguồn.
- Thảo luận và góp ý tính năng mới tại **[GitHub Discussions](https://github.com/isthaison/gotv/discussions)** hoặc [GitHub Issues](https://github.com/isthaison/gotv/issues).
- Mọi đóng góp code cần vượt qua kiểm thử: `./gtv.sh test` (Linux/macOS) hoặc `.\gtv.cmd test` (Windows).

## Star History & Stargazers

<a href="https://star-history.com/#isthaison/gotv&Date">
 <picture>
   <source media="(prefers-color-scheme: dark)" srcset="https://api.star-history.com/svg?repos=isthaison/gotv&type=Date&theme=dark" />
   <source media="(prefers-color-scheme: light)" srcset="https://api.star-history.com/svg?repos=isthaison/gotv&type=Date" />
   <img alt="Star History Chart" src="https://api.star-history.com/svg?repos=isthaison/gotv&type=Date" />
 </picture>
</a>

Cảm ơn các bạn đã ủng hộ dự án! Xem danh sách chi tiết những người đã star tại **[GitHub Stargazers](https://github.com/isthaison/gotv/stargazers)**.

## Code signing policy

Free code signing provided by [SignPath.io](https://signpath.io/), certificate by [SignPath Foundation](https://signpath.org/). *(Tích hợp sẵn trong CI; kích hoạt khi được SignPath Foundation duyệt.)*

- **Team roles:** Approver, Author & Maintainer: [`@isthaison`](https://github.com/isthaison). Mọi thay đổi lên nhánh `main` đều đi qua Pull Request (bật Branch Protection).
- **Privacy policy:** This program will not transfer any information to other networked systems unless specifically requested by the user or the person installing or operating it. Xem chi tiết tại **[Privacy Policy](https://isthaison.github.io/gotv/privacy.html)**.
- **Full policy:** Xem **[docs/code-signing-policy.md](docs/code-signing-policy.md)**.

Giấy phép: [MIT](LICENSE).
