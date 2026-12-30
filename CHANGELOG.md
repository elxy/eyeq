# Changelog

All notable changes to EyeQ are documented in this file.

## [Unreleased]

## [0.1.0] - 2026-12-30

### Added
- **HDR Vivid 1.0 rendering** (`--hdrvivid-render`): GPU dynamic tone-mapping curve targeting `--target-display-nits`.
- **Unified mapping-target HDR workflow**: `--target-display-nits <nits|sdr>`, `--tone-mapping {system,clip,clip-rgb,spline}`, `--reference-white <nits>`, and `--default-mastering-nits <nits>`.
- **Blackmagic Design DeckLink monitoring** (optional macOS Apple Silicon build with `-DEYEQ_ENABLE_DECKLINK=ON`): `--monitor-status`, `--monitor-device`, `--monitor-mode`, `--monitor-connection`, `--monitor-pixel-format`, `--monitor-color`, plus standalone `decklink-catalog` and `decklink-test-signal` tools.
- **On-screen hotkey help overlay** (`H` / `?`, dismissed with `H`, `?`, or `Esc`).
- **Borderless fullscreen** (`--full-screen` and `F` hotkey; `Esc` leaves fullscreen before quitting).
- **Automatic display-matrix rotation** by default with `--no-autorotate` override.
- **Frame interpretation diagnostics**: `Video #N rendered as:` startup log, limited-range RGB warning, and consistent YCbCr matrix/range handling when saving frames with `Ctrl + S`.
- **Documentation & community files**: English and Chinese [HDR Display and Luminance Mapping](./docs/HDR_DISPLAY.md) guides, revamped README with mode diagrams and comparison/platform matrices, verbatim [LICENSE](./LICENSE) (LGPL-2.1-or-later), [THIRD_PARTY_NOTICES.md](./THIRD_PARTY_NOTICES.md), [CONTRIBUTING.md](./CONTRIBUTING.md), [CHANGELOG.md](./CHANGELOG.md), and GitHub Issue/PR templates.
- **Automated test suites & CI**: CPU contract/player tests and `clang-format` check wired into GitHub Actions CI, plus optional headless Vulkan GPU test suites under `tests/`.

### Changed
- Grouped and cleaned up `eyeq --help` output and keyboard control reference.
- Simplified macOS Homebrew installation instructions (the formula signs the installed binary automatically).
- Shared a single display-linear rendering and output-encoding stage between the desktop window and DeckLink monitor, disabling dithering in the presentation hop.
- Removed the application-side ICC profile option (`--icc-profile`).

### Fixed
- Keep the Slide split line visible while holding `R` to inspect the reference video.
- Detect HDR properly from a mapped Dolby Vision RPU.
- Prevent VAAPI surface pool exhaustion on Linux.
- Fallback to literal `"VK_KHR_portability_subset"` when building against newer Vulkan headers (1.4.370+) that removed the beta macro.
- Fix OSD blending on non-sampleable Vulkan swapchain images.

## [0.0.4] - 2026-03-19

- Single-video frame offset alignment (`N + A/D/arrows`, `N + F5`, `F5`), OSD display (`I`), and frame-stepping improvements.

## [0.0.3] - 2026-03-18

- Added customizable SDR reference white level for SDR-in-HDR comparison (later unified into `--reference-white`).

## [0.0.2] - 2026-03-18

- Added Windows (MSYS2 UCRT64) pre-built `.zip` artifacts to GitHub Releases.

## [0.0.1] - 2026-03-18

- Initial release with Fill / Slide / Grid display modes, 10-bit / HDR10 / Dolby Vision support via libplacebo + FFmpeg + SDL3, and Homebrew tap automation.
