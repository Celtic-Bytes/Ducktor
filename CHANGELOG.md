# Changelog

All notable changes to Ducktor are documented in this file.

The format is based on [Keep a Changelog](https://keepachangelog.com/en/1.1.0/).

## [0.4.0](https://github.com/Celtic-Bytes/Ducktor/compare/v0.3.1...v0.4.0) - 2026-11-29

### Added

- Hy-MT3 1.8B and 7B (Q4_K_M) translation models from Tencent, released November 2026 — the first Hy-MT models in the catalog to support Catalan
- A `hymt3` sampler preset in the translation helper with the official Hy-MT3 parameters (temperature 0.7, top-p 0.6, top-k 20, repetition penalty 1.05); the existing `hymt2` and greedy presets are unchanged
- The translation page footer shows the model in use ("Selected model: …") and, when no model is installed, a "Choose a model" button that opens the settings on the Translation tab; the spell-check page notes that it uses the bundled dictionaries and needs no model

### Changed

- Hy-MT3 7B (Q4_K_M) is now the recommended translation model; Index-Translate 2B is no longer marked as recommended

### Removed

- Hy-MT2 1.8B and 7B (Q4_K_M) were removed from the catalog; already installed files are kept, and a saved selection of a retired model falls back to an installed model without downloading anything

### Fixed

- Selecting an already-installed model with its card's "Use" button no longer left the "Model in use" selector showing the previous model

## [0.3.1](https://github.com/Celtic-Bytes/Ducktor/compare/v0.3.0...v0.3.1) - 2026-11-28

### Fixed

- The ONNX Runtime download now comes from the pinned NuGet package (`Microsoft.ML.OnnxRuntime` 1.22.0, SHA-256 verified) instead of the removed `microsoft/onnxruntime` GitHub release, fixing every package build that failed while configuring Piper
- The Piper build on MSVC 14.52 (Visual Studio 2026) now applies a build-time patch adding the missing `__has_include_next` fallback for its nested espeak-ng, fixing the `C7780`/`C1017` errors
- The Arch PKGBUILD is updated for v0.3.1: the v0.3.0 backport patch (local file, its `sha256sums` entry, the `prepare()` guard and `patch` from `makedepends`) is removed from the Arch packaging — the v0.3.1 sources carry the fixes upstream — and the release procedure is documented; the final tarball checksum is corrected once the tag exists

## [0.3.0](https://github.com/Celtic-Bytes/Ducktor/compare/v0.2.1...v0.3.0) - 2026-11-26

### Added

- Language favorites in the translation and spell-check language menus: click the star beside a language to keep it pinned at the top of the list; the choice is shared and remembered across restarts
- The currently selected language is highlighted in the open menu with a soft yellow background and yellow border, and the menu opens scrolled to the top

## [0.2.1](https://github.com/Celtic-Bytes/Ducktor/compare/v0.2.0...v0.2.1) - 2026-11-10

### Changed

- The spell-check tab defaults to English instead of following the interface language, and the language chosen for a check is remembered across restarts

### Fixed

- The suggestion popup jumped to a neighboring misspelled word while the cursor travelled from the hovered (or clicked) word to its suggestions, so the wrong word's suggestions could be applied

## [0.2.0](https://github.com/Celtic-Bytes/Ducktor/compare/v0.1.1...v0.2.0) - 2026-11-10

### Added

- Spelling tab: offline spell-check built on Hunspell for Spanish, English, French, German and Italian, with the dictionaries bundled in the packages
- The error list shows each misspelled word with its context and up to eight suggestion chips; clicking a suggestion replaces the word and re-checks the text
- Copy and clear buttons for the text to check

## [0.1.1](https://github.com/Celtic-Bytes/Ducktor/compare/v0.1.0...v0.1.1) - 2026-11-06

### Added

- RPM package for the Fedora family (Fedora, openSUSE, ...): `ducktor-<version>-1.x86_64.rpm`
- `.tar.xz` package with the same FHS layout as the `.deb`, for distributions without a native package
- macOS DMG with a link to `/Applications` for drag-and-drop installation
- macOS `.pkg` installer that puts `Ducktor.app` in `/Applications`
- The Arch PKGBUILD in [packaging/arch](packaging/arch) is validated by the release workflow on every tag

### Changed

- The welcome window is centered and only re-appears when the app version changes
- The welcome message now includes a note about the expected translation quality

### Fixed

- A build path was leaking into the speech synthesis helper's RPATH in the Linux packages
- The speech synthesis libraries (libpiper, ONNX Runtime) were not shipped when building on systems where libpiper installs to `lib64`

## [0.1.0](https://github.com/Celtic-Bytes/Ducktor/releases/tag/v0.1.0) - 2026-11-04

### Added

- Initial alpha release
- Translation of typed or dictated text with local AI models (llama.cpp)
- Speech transcription with local models (whisper.cpp)
- Read-aloud of the translation with local voices (Piper)
- Interface in English, Spanish, French, Italian and German
- Model and voice downloads from Hugging Face, pinned by revision and checksum, with each license shown before downloading
- Welcome window on first launch
- Packages: `.deb` and AppImage for Linux, Flatpak, a portable ZIP for Windows, and a ZIP for macOS
