# Changelog

## [Unreleased]

### Added
- **Dynamic macros** (`engine/macro.c`): supports `{{date}}`, `{{date_iso}}`, `{{time}}`, `{{datetime}}`, `{{year}}`, `{{month}}`, and `{{day}}` templates in `macros.txt` across Linux, Windows, and macOS. Built-in shortcuts: `;date`, `;iso`, `;time`, `;now`.
- **Windows ARM64** (`Makefile.win`, `windows/installer.iss`, `build-windows.yml`): native `windows-11-arm` (`CLANGARM64`) build, tests, and `gotv-<version>-arm64-setup.exe` installer.
- **Fcitx5 parity** (`linux/fcitx5/engine.cpp`): shared learned vocabulary/corrections (`learned-words.txt`, `learned-corrections.txt`), native `StatusArea` quick menu (`Telex ↔ VNI`, modern tone, dictionary suggestions, Settings), `Left`/`Right` horizontal candidate navigation, and clean `deactivate()`.
- **Smart Linux installer** (`install.sh`): auto-detects Fcitx5 vs IBus environments and adds `--ibus` override plus Arch/AUR guidance.

## [1.0.4] - 2026-12-30

### Fixed
- macOS: removed duplicate `downloadDevGifs:` method in `GtvAppDictWindow` so `Build macOS Release` compiles cleanly.
- Docs: added SignPath Foundation code signing policy (`docs/code-signing-policy.md`, `README.md`) and WinGet package status (`isthaison.GoTV`).

## [0.9.33] - 2026-11-28

### Changed
- Linux: The GTK data manager now applies the selected dark or light palette to the dialog content, so its data table and controls match Settings. VS Code now defaults IntelliSense to the Linux configuration and resolves the engine headers without a stale Windows CMake path.
