<div align="center">

<img src="./scripts/eyeq.png" width="96" alt="EyeQ logo" />

# EyeQ

**Multi-video subjective quality comparison tool for HDR10, Dolby Vision, HDR Vivid, and lossless/near-lossless visual assessment.**

[![Release](https://img.shields.io/github/v/release/elxy/eyeq?include_prereleases)](https://github.com/elxy/eyeq/releases)
[![CI](https://img.shields.io/github/actions/workflow/status/elxy/eyeq/ci.yml?label=CI)](https://github.com/elxy/eyeq/actions/workflows/ci.yml)
[![License: LGPL v2.1+](https://img.shields.io/badge/License-LGPL%20v2.1%2B-blue.svg)](./LICENSE)
[![Platforms](https://img.shields.io/badge/Platforms-macOS%20%7C%20Linux%20%7C%20Windows-lightgrey)](#platform-support)

[中文文档](./docs/README_zh.md) · [HDR Display Guide](./docs/HDR_DISPLAY.md) · [Build from Source](./docs/INSTALL.md) · [Changelog](./CHANGELOG.md) · [Contributing](./CONTRIBUTING.md)

</div>

---

EyeQ is built with **FFmpeg**, **libplacebo (Vulkan)**, and **SDL3** for video engineers, codec researchers, and colorists who need accurate, color-managed A/B and multi-stream visual evaluation—without hidden dithering, unwanted post-processing, or HDR tone-mapping surprises.

## Quick Start

```sh
# Compare 2 videos side-by-side with mouse swipe (Slide mode is automatic for 2 videos)
eyeq encode_a.mp4 encode_b.mp4

# Compare 3–10 videos with instant 0–9 key switching (Fill mode is automatic for 3+ videos)
eyeq encode_0.mp4 encode_1.mp4 encode_2.mp4

# HDR subjective quality assessment with a reference video (hold R to inspect reference)
eyeq --ref source.mkv --target-display-nits 1000 encode_a.mp4 encode_b.mp4
```

## Comparison Modes

EyeQ provides three synchronized viewing modes, all sharing zoom, pan, frame-stepping, per-video offset alignment, and color management:

| Mode | Layout | How It Works | Best For |
|---|---|---|---|
| **Slide** *(default for 2 videos)* | Split screen with a vertical divider | Move the mouse left/right to swipe between video A and B; hold `T` to swap sides | Fine local detail & edge comparison between two encodes |
| **Fill** *(default for 1 or 3+ videos)* | Full window, one video at a time | Press `0`–`9` to switch instantaneously across up to 10 videos | Blind / multi-encode switching without spatial eye movement |
| **Grid** (`--display-mode grid`) | Synchronized multi-cell grid (`--grid-size WxH`) | View 2–10 videos or image folders side-by-side simultaneously | Scanning multiple bitrates, presets, or image directories at once |

```text
         Slide (--display-mode slide)                Fill (--display-mode fill)              Grid (--display-mode grid)
      ┌──────────────┬──────────────┐            ┌────────────────────────────┐          ┌──────────────┬──────────────┐
      │              │              │            │                            │          │   Video 0    │   Video 1    │
      │   Video A    ┃   Video B    │            │      Video N (0–9)         │          ├──────────────┼──────────────┤
      │          ◄── ┃ ──►          │            │   instant full-frame cut   │          │   Video 2    │   Video 3    │
      └──────────────┴──────────────┘            └────────────────────────────┘          └──────────────┴──────────────┘
```

### Inspection & Fidelity Tools

Beyond basic playback, EyeQ includes dedicated tools for lossless / near-lossless evaluation:

- **Instant Reference Toggle (`--ref` + hold `R`)** — Jump to the ground-truth reference at any time and release to return, keeping your exact zoom, pan, and Slide split line intact.
- **Reference Flicker (`--flicker <secs>`)** — Automatically alternate between the test video and reference during playback to expose subtle banding, ringing, or temporal flicker.
- **Difference Amplification (`--amplify <ratio>`)** — Amplify (`> 1`) or attenuate (`< 1`) pixel differences relative to `--ref` to make near-lossless artifacts immediately visible.
- **Per-Video Frame Alignment (`N + A/D/arrows`, `F5`)** — Hold digit key `N` and step/seek to align out-of-sync encodes on the fly; offsets persist across global seeks.
- **Exact Frame Export (`Ctrl + S` / `Ctrl + E`)** — Save either the filtered source frame (`PNG`) or the exact GPU-rendered frame after EyeQ's mapping (`DPX`).
- **DeckLink Reference Monitoring** — Output the same color-managed composition to a Blackmagic Design SDI/HDMI reference monitor (`v210`/`r210`, SDR BT.709 or HDR PQ BT.2020).

## Comparison with `video-compare`

| Capability | EyeQ | [video-compare](https://github.com/pixop/video-compare) |
|---|---|---|
| Rendering backend | libplacebo (Vulkan) | SDL2 software / GPU |
| High bit-depth & HDR10 | Native 10/12/16-bit PQ & HLG | Limited / SDR-focused |
| Dolby Vision (Profile 5/8) & HDR Vivid | Built-in GPU reshaping & curve mapping | No |
| Explicit luminance target & tone mapping | `--target-display-nits`, `clip`/`clip-rgb`/`spline`/`system` | No |
| Simultaneous video inputs | 1–10 videos | 2 videos |
| Display modes | Slide, Fill (0–9 switch), Grid | Split, Stack, Subtract |
| Reference workflow | `--ref` hold-`R`, `--flicker`, `--amplify` | Diff modes |
| Per-video frame alignment | Live per-video offset (`N + A/D/arrows`) | Startup time shift |
| Broadcast monitor output | Blackmagic DeckLink SDI/HDMI (optional) | No |

## Platform Support

| Platform | Pre-built Binaries | Hardware Decoding | HDR Desktop Output | DeckLink Monitoring |
|---|---|---|---|---|
| **macOS (Apple Silicon, arm64)** | Homebrew & `.tar.gz` | VideoToolbox | Native EDR / Reference Modes | Supported (build from source) |
| **macOS (Intel, x86_64)** | Build from source | VideoToolbox | Native EDR | Not supported |
| **Linux (x86_64)** | Homebrew, AppImage & `.tar.gz` | VAAPI, CUDA | Vulkan / compositor dependent | Not supported |
| **Windows (x86_64)** | `.zip` (MSYS2 UCRT64) | D3D12VA, D3D11VA, DXVA2, CUDA | Vulkan / OS HDR dependent | Not supported |

## Installation

On macOS and Linux, installing via Homebrew is recommended. On Windows, use the pre-built `.zip` from Releases or build under MSYS2. See [INSTALL.md](./docs/INSTALL.md) for building from source (including DeckLink support).

### Homebrew (macOS / Linux)

```sh
brew tap elxy/eyeq
brew install eyeq
```

> **Note:** On macOS, the Homebrew formula automatically re-links and ad-hoc signs the binary during installation. If macOS Gatekeeper still blocks execution after upgrading, run `codesign --force --deep --sign - "$(brew --prefix)/bin/eyeq"`.

### Pre-built Binaries

Download the archive for your platform from [Releases](https://github.com/elxy/eyeq/releases) and extract it.

On macOS, remove the quarantine attribute before running:

```sh
xattr -cr <extracted_directory>
```

## Usage

### Display Modes & Main Video

```sh
# Toggle comparison (Fill mode; keys 0–9 switch up to 10 videos)
eyeq --display-mode fill <test_0> <test_1>

# Side-by-side swipe comparison (Slide mode; default when 2 videos are passed)
eyeq --display-mode slide <test_a> <test_b>

# Multi-video grid comparison (Grid mode)
eyeq --display-mode grid <test_0> <test_1> <test_2> <test_3>

# Fidelity comparison with reference video (hold R to view reference)
eyeq --display-mode slide --ref <ref> <test_a> <test_b>

# Specify the main video (other videos align to its resolution and color space)
eyeq --display-mode slide --ref <ref> <test_a> --main <test_b>
```

### Image Sequences Across Directories

```sh
eyeq --display-mode grid '<test_0>/*.jpg' '<test_1>/*.png' '<test_2>/*.jpg'
```

Image sequences are handled by FFmpeg's [image2 demuxer](https://ffmpeg.org/ffmpeg-formats.html#image2-1) and work in `fill`, `slide`, and `grid` modes:
- `'dir/*.jpg'` — glob pattern matching all `.jpg` files sorted by filename. **Quote it** so the shell does not expand it into separate video arguments.
- `dir/%04d.jpg` — numbered sequence pattern matching `0000.jpg`, `0001.jpg`, `0002.jpg`, …

Passing a bare directory path (e.g. `./images/`) is not supported.

> **Note:** EyeQ selects the `pattern_type` that the linked FFmpeg build actually supports. The legacy `dir/%*.jpg` syntax (required by `pattern_type=glob_sequence`, removed in FFmpeg 8.x) is accepted and automatically rewritten to plain glob with a warning. If FFmpeg is built without glob support (`HAVE_GLOB`), EyeQ reports this explicitly—use the numbered sequence pattern instead.

### Filters

```sh
# Apply a global FFmpeg filter to all videos (e.g. fix missing color tags)
eyeq <test_0> <test_1> --filter setparams=color_trc=bt709:color_primaries=bt709

# Apply per-video filters with the '@' separator (untagged inputs fall back to --filter)
eyeq <test_0>@"setparams=color_trc=bt709" <test_1>@"format=rgb48le"

# Change the separator when filenames contain '@'
eyeq --filter-sep '#' user@host.mp4#"filter1" test.mp4#"filter2"
```

### Hardware Decoding

```sh
# Automatically select an available hardware decoder (default)
eyeq --hardware-decoder auto <test_0> <test_1>

# Explicitly select macOS VideoToolbox or Linux VAAPI
eyeq --hardware-decoder videotoolbox <test_0> <test_1>
eyeq --hardware-decoder vaapi <test_0> <test_1>
```

Supported decoders: `auto` (default), `none`, `videotoolbox` (macOS), `vaapi` (Linux), `cuda` (NVIDIA), `d3d12va` (Windows), `d3d11va` (Windows), `dxva2` (Windows).

### HDR Display & Luminance Mapping

```sh
# Default: EyeQ does not map luminance and leaves it to the system (HDR10 matches QuickTime)
eyeq <test_0> <test_1>

# Subjective quality assessment: map to 1000 nits (on macOS, use "HDR Video (P3-ST 2084)" for absolute luminance)
eyeq --target-display-nits 1000 <test_0> <test_1>

# Clip highlights above the target instead of rolling them off (simulates a reference monitor)
eyeq --target-display-nits 1000 --tone-mapping clip <test_0> <test_1>

# Map HDR to SDR on an SDR display
eyeq --target-display-nits sdr <test_0> <test_1>

# Compare an SDR video with an HDR video (a mapping target is required when the main video is SDR)
eyeq --target-display-nits sdr <sdr_video> <hdr_video>

# HDR images lacking color tags or a mastering peak (e.g. DPX, JPEG XL)
eyeq --filter setparams=color_primaries=bt2020:color_trc=smpte2084 --default-mastering-nits 1000 <a.dpx> <b.jxl>

# HDR Vivid: map with the Vivid curve to the target display luminance
eyeq --hdrvivid-render --target-display-nits 1000 <test_0> <test_1>
```

When a mapping is needed but no mapping target is given, EyeQ fails and tells you what to add. For mapping rules, macOS reference vs non-reference modes, dynamic metadata, and multi-video comparison, see [HDR Display and Luminance Mapping](./docs/HDR_DISPLAY.md).

### DeckLink Reference Monitoring

Requires a source build with `-DEYEQ_ENABLE_DECKLINK=ON` (macOS Apple Silicon; see [INSTALL.md](./docs/INSTALL.md#decklink-support)):

```sh
# Inspect available devices, connections, and native modes (read-only)
eyeq --monitor-status

# Output to a 1000-nit PQ reference monitor via DeckLink
eyeq --monitor-device auto --target-display-nits 1000 <test_0> <test_1>
```

## Controls

### Switching & Comparison

| Key / Input | Action |
|---|---|
| `0`–`9` | Switch to video 0–9 (triggers on key release) |
| `R` *(hold)* | Show reference video (releases back on key up) |
| `T` *(hold)* | Swap left/right videos in Slide mode (releases back on key up) |
| Mouse movement *(Slide)* | Move the split divider |

### Playback & Frame Stepping

| Key | Action |
|---|---|
| `Space` | Pause / Play |
| `A` / `D` | Step backward / forward 1 frame |
| `←` / `→` | Seek backward / forward 1 second |
| `↑` / `↓` | Seek backward / forward 5 seconds |
| `[` (`Page Up`) / `]` (`Page Down`) | Seek backward / forward 1 minute |
| `Shift + [` (`Home`) / `Shift + ]` (`End`) | Seek backward / forward 10000 seconds |
| `Shift + S` | Seek to the relative time at cursor X position |

### Single-Video Frame Offset Alignment

Hold digit key `N` as a modifier, then press an action key (multiple digit keys can be held simultaneously; offsets are preserved across global seeks):

| Key | Action |
|---|---|
| `N + A` / `N + D` | Step video `N` backward / forward 1 frame |
| `N + ←` / `N + →` | Seek video `N` backward / forward 1 second |
| `N + ↑` / `N + ↓` | Seek video `N` backward / forward 5 seconds |
| `N + [` (`Page Up`) / `N + ]` (`Page Down`) | Seek video `N` backward / forward 1 minute |
| `N + F5` | Reset video `N` offset (re-align with main video) |
| `F5` | Reset all video offsets (re-align all videos with main video) |

### View, Window & Export

| Key / Input | Action |
|---|---|
| Mouse wheel | Zoom in/out (centered on cursor) |
| Middle mouse drag | Pan the video |
| `Z` | Reset zoom and position (fit to window) |
| `I` | Toggle OSD (On-Screen Display) |
| `H` / `?` | Toggle on-screen hotkey help |
| `F` | Toggle fullscreen |
| `X` | Force refresh (press multiple times if the window goes black after resizing) |
| `Ctrl + S` | Save source frame as `<frame_number>.<video_id>.<filename>.png` |
| `Ctrl + E` | Save rendered frame (after EyeQ's mapping) as `render_<frame_number>.<video_id>.<filename>.dpx` |
| `Esc` | Close help / leave fullscreen / quit |
| `Q` | Quit |

## Command-Line Options

### Comparison & Display

| Option | Description |
|---|---|
| `<videos>` | Video files, image sequence patterns, or URLs to compare (1–10 inputs) |
| `--ref` | Specify the reference video (defaults to main video unless `--main` is set) |
| `--main` | Specify the main video; other videos match its resolution and (without `--target-display-nits`) output color space |
| `--display-mode {fill,slide,grid}` | Display mode; defaults to `slide` for 2 videos, `fill` otherwise |
| `--flicker <secs>` | Alternate between reference and test video at the given interval during playback |
| `--amplify <ratio>` | Scale pixel differences relative to `--ref` (`> 1` amplifies, `< 1` attenuates) |
| `--window-size <WxH>` | Window resolution, e.g. `1920x1080` (mutually exclusive with `--full-screen`) |
| `--full-screen` | Start in borderless fullscreen at desktop resolution (mutually exclusive with `--window-size`) |
| `--grid-size <WxH>` | Columns and rows in `grid` mode, e.g. `2x2` (default: auto) |
| `--high-dpi {auto,yes,no}` | High-DPI mode (default: `auto`) |

### Filters & Orientation

| Option | Description |
|---|---|
| `--filter <filter>` | Default [FFmpeg filter](https://ffmpeg.org/ffmpeg-filters.html) applied to videos without a per-video filter |
| `--filter-sep <sep>` | Separator for per-video filters appended to paths (default: `@`) |
| `--no-autorotate` | Disable automatic display-matrix rotation (by default, EyeQ inserts `transpose`/`hflip`/`vflip` before per-video filters, downloading hardware frames to system memory) |

### HDR & Color

| Option | Description |
|---|---|
| `--target-display-nits <nits\|sdr>` | Mapping target: peak nits for PQ HDR output, or `sdr` for SDR output. Also sets the HDR Vivid target luminance and DeckLink monitor peak. No default: without it EyeQ leaves mapping to the system |
| `--tone-mapping {system,clip,clip-rgb,spline}` | Handling above the mapping target: `system` (default without `--target-display-nits`), `clip` (hue-preserving), `clip-rgb` (per-channel), `spline` (highlight roll-off; default with `--target-display-nits`). Does not affect `--hdrvivid-render` |
| `--reference-white <nits>` | SDR reference white in nits (default: `203`, ITU-R BT.2408), used for SDR-in-HDR and SDR monitoring |
| `--default-mastering-nits <nits>` | Fallback mastering peak in nits for HDR sources without one; sources carrying a peak are unaffected |
| `--hdrvivid-render` | Map HDR Vivid 1.0 sources using the Vivid dynamic curve on the GPU (requires `--target-display-nits`) |

### Scaling, Decoding, Playback & Export

| Option | Description |
|---|---|
| `--scale-method <method>` | Picture scaling for up- and downscaling in encoded space: `nearest` (default), `bilinear`, `bicubic`, `lanczos`, `ewa_lanczos`, `ewa_lanczossharp`, `mitchell`, `catmull_rom`, `spline36`, `spline64` |
| `--plane-scale-method <method>` | Chroma plane interpolation method (default: `lanczos`) |
| `--hardware-decoder <decoder>` | `auto` (default), `none`, `videotoolbox`, `vaapi`, `cuda`, `d3d12va`, `d3d11va`, `dxva2` |
| `--seek-to <secs>` | Start playback at the specified time in seconds |
| `--seek-to-frame <N>` | Start playback from the Nth frame (0-based) |
| `--save-in-source` | Save `Ctrl + S` / `Ctrl + E` frames next to the source video instead of the current working directory |
| `--save-format <format>` | Source-frame save format (default: `png`) |
| `--save-render-format <format>` | Rendered-frame save format (default: `dpx`) |

### DeckLink Monitoring & Logging

| Option | Description |
|---|---|
| `--monitor-status` | Print the read-only DeckLink device/mode catalog and exit; enables nothing |
| `--monitor-device <auto\|selector>` | Enable DeckLink monitoring (`auto`, `index:<n>`, or `id:<persistent-id>`); requires `--target-display-nits` |
| `--monitor-mode <auto\|WxH@N\|WxH@N/D>` | Native monitor mode, e.g. `3840x2160@50` or `3840x2160@30000/1001` (default: `auto`) |
| `--monitor-connection {auto,sdi,hdmi}` | Output connection; `auto` (default) follows active output, preferring SDI |
| `--monitor-pixel-format {v210,r210}` | Output pixel format (default: `v210`) |
| `--monitor-color {auto,sdr709,pq2020}` | Color target; `auto` (default) follows `--target-display-nits` (`pq2020` for nits, `sdr709` for `sdr`) |
| `--loglevel <level>` | `off`, `critical`, `error`, `warning`, `info` (default), `debug`, `trace` |
| `--debug` | Shorthand for `--loglevel debug` |

### Environment Variables

- `EYEQ_FRAME_CACHE`: Override the automatic frame cache size. By default, EyeQ adjusts cache depth based on total video resolution: 32 frames for ≤ 8K, 16 frames for > 8K, and 8 frames for > 16K total pixels. Set to a positive integer to use a fixed cache size.

## FAQ

1. **Why does a video look different in QuickTime and EyeQ?**

   The reason depends on the video type:
   - For HDR10, by default EyeQ, like QuickTime, leaves both the luminance mapping and the color conversion to the display to macOS; as measured, the pixels the two send to the screen differ by less than 1%. The remaining small difference presumably comes from different decoding implementations, e.g. chroma upsampling (EyeQ uses `lanczos` by default, adjustable with `--plane-scale-method`); this is not confirmed. With `--target-display-nits`, EyeQ maps first, and a video mastered above the target looks different from QuickTime. See [HDR Display and Luminance Mapping](./docs/HDR_DISPLAY.md).
   - For BT.709, macOS also converts the colors to the display for both, so the colors match; the difference is the transfer function: QuickTime decodes R'G'B' to RGB using EOTF ≈ 1.961 gamma, while EyeQ uses BT.1886 (≈ 2.4 gamma) (measured about 1.95 and 2.38), so QuickTime's shadows and midtones are brighter.
     - QuickTime can also use BT.1886 if the MOV file's nclc tag is set to 1-2-1. See [Quicktime Color Management: why so many ISSUES?!](https://www.youtube.com/watch?v=1QlnhlO6Gu8).

   Other possible causes include: the picture scaling algorithm (when the video resolution differs from the window's pixels), deblocking, deringing, bit-depth dithering, and some players even apply color enhancement. Compared to [libplacebo's default rendering settings](https://code.videolan.org/videolan/libplacebo/-/blob/v7.351/src/renderer.c?ref_type=heads#L201), EyeQ does not dither at any stage, and lets you adjust the picture scaling and chroma upsampling algorithms separately with `--scale-method` and `--plane-scale-method`.

2. **Does a saved PNG frame look the same in Preview as in EyeQ?**

   EyeQ uses the FFmpeg library to save video frames as PNG. For frames without an ICC profile and not in sRGB, `color_primaries` and `color_trc` are written into the `cICP` tag.

   For HDR10, the `cICP` tag's `color_trc` is BT.2100 (PQ), and macOS reuses the HDR rendering pipeline, so Preview and QuickTime display consistently.

   For BT.709, FFmpeg writes a `cICP` tag (BT.709) and a `gAMA` tag (1/2.2). As measured:
   - Preview uses the `cICP` tag and renders BT.1886 (2.4 gamma), matching EyeQ within about 2%.
   - QuickTime renders BT.709 video with a gamma of about 1.96 (see question 1), so it looks brighter than both. Writing `gAMA` as 1.961 and removing the `cICP` tag makes Preview match QuickTime.
   - Viewers that ignore `cICP` render with `gAMA` or as sRGB, which is brighter than EyeQ, especially in the shadows.

3. **Can I compare HDR and SDR videos simultaneously?**

   Yes. If the main video is HDR, compare them directly: SDR videos are placed into the HDR output at the reference white (`--reference-white`, default 203 nits). If the main video is SDR, `--target-display-nits` (`sdr` or a value in nits) is required; see [HDR Display & Luminance Mapping](#hdr-display--luminance-mapping).

4. **Incompatible pixel format (e.g. `pl_map_avframe_ex() failed`)**

   Some pixel formats are not supported by libplacebo's Vulkan backend—either the format has incompatible component strides (e.g. `y210le`) or no matching GPU texture format exists (e.g. `bgr8`). EyeQ automatically appends a `format=rgb48le` filter to convert the pixel format via FFmpeg. If you have already specified a `format=` filter manually, EyeQ will not override it—in that case, try `--filter format=rgb48le`.

5. **How do I play back a DPX frame saved via `Ctrl + E`?**

   FFmpeg cannot read the PQ/HLG and the peak recorded in the DPX header. Restore the color space with `setparams` and supply the peak with `--default-mastering-nits`:

   ```sh
   eyeq --default-mastering-nits 1000 \
     'render_0001.0.foo.mkv.dpx@setparams=color_primaries=bt2020:color_trc=smpte2084'
   ```

   Use the output peak the frame was saved with: the `--target-display-nits` value if one was given, otherwise the source's mastering peak. Use `color_trc=arib-std-b67` for HLG. For the reason, see section 6 of [HDR Display and Luminance Mapping](./docs/HDR_DISPLAY.md).

6. **Why does `setparams=range=limited` have no effect on an RGB video (e.g. DPX)?**

   FFmpeg defines `color_range` for YCbCr (and luma) only; in its model RGB is always full range. swscale ignores the range of RGB input and output, and since FFmpeg 7.0 libavfilter resets the range of RGB links to full. libplacebo follows this convention: `pl_frame_from_avframe()` forces full range for every RGB pixel format, and the tag on the frame is dropped. The renderer itself can decode limited-range RGB, but the FFmpeg bridge never asks for it.

   Narrow-range RGB does exist in broadcast (ITU-R BT.2100 defines it, and SDI RGB 4:4:4 often uses it), and a DPX header cannot always tell it apart from full range. EyeQ keeps the FFmpeg/libplacebo convention and warns (`RGB frame is tagged as limited range`) when an RGB frame carries the `tv` tag. To display such content correctly, expand it to full range in the filter. For 16-bit RGB (black 4096, white 60160):

   ```sh
   eyeq 'foo.dpx@setparams=color_primaries=bt2020:color_trc=smpte2084,lutrgb=r=clip(floor((val-4096)*65535/56064+0.5)\,0\,65535):g=clip(floor((val-4096)*65535/56064+0.5)\,0\,65535):b=clip(floor((val-4096)*65535/56064+0.5)\,0\,65535)'
   ```

   For N-bit content the constants are black = 16·2^(N-8), span = 219·2^(N-8) and max = 2^N-1; the warning prints the expression for the frame's bit depth. Do not add `range=limited`: after `lutrgb` the data is full range.

   The `Video #N rendered as:` line at startup shows how the renderer actually reads each video, including tags that are ignored or overridden and defaults that are filled in.

7. **Does a frame saved with `Ctrl + S` match what EyeQ displays?**

   `Ctrl + S` saves the frame after the filters (including autorotate) and before rendering; FFmpeg (swscale) converts YCbCr to the RGB that PNG needs, while the display is rendered by libplacebo on the GPU. EyeQ keeps the two consistent on these points, following libplacebo's rules:
   - YCbCr matrix: the frame's matrix tag is used. When it is missing or not implemented by libplacebo, EyeQ fills it in right after decoding with libplacebo's rule (BT.709 when width ≥ 1280 or height > 576, BT.601 otherwise), and both saving and display use it instead of swscale's default BT.601. The startup line `Video #N rendered as:` then says `matrix guessed from size`.
   - Range: YCbCr follows the frame's tag and is limited when untagged; RGB is always full (see the previous question).

   Differences that remain:
   - Matrices swscale does not implement (YCgCo, BT.2020-CL, ICtCp, ...): displayed correctly, saved with BT.601 and a warning.
   - Dolby Vision: the base layer is saved without the RPU reshaping.
   - Chroma upsampling differs (spline when saving, lanczos by default for display), so chroma edges differ slightly.
   - Saving applies no tone mapping or gamut mapping; primaries/transfer are only written to the PNG as tags (see question 2). Use `Ctrl + E` to save the rendered frame that matches the screen.

## License

This software is licensed under the GNU Lesser General Public License (LGPL) version 2.1 or later. See [LICENSE](./LICENSE) and [THIRD_PARTY_NOTICES.md](./THIRD_PARTY_NOTICES.md) for details.
