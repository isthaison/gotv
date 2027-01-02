# Changelog

## [Unreleased]

### Added
- **Lightweight offline next-word prediction** (`engine/ngram.c`, `data/ngrams.txt`): pure-C bigram/trigram predictor (<1ms, zero external deps) with personal frequency learning (`learned-ngrams.txt`), accent-folded context fallback, noise filtering, case-insensitive deduplication, `gtv_ngram_stats()` API, and cross-OS real-time sentence context on Linux (IBus & Fcitx5), Windows (TSF x64 & ARM64, cleared on focus switch/`Deactivate`), and macOS (InputMethodKit).
- **Dynamic macros** (`engine/macro.c`, `data/macros.txt`): supports `{{date}}`, `{{date_iso}}`, `{{time}}`, `{{datetime}}`, `{{year}}`, `{{month}}`, and `{{day}}` templates across Linux, Windows, and macOS, plus expanded default shortcuts (`data/macros.txt`: 17 → 42 lines).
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
