# Third-Party Component Notices

EyeQ is licensed under the GNU Lesser General Public License (LGPL) version 2.1 or later (see [LICENSE](./LICENSE)).

This software uses the following third-party open-source components:

1. **FFmpeg** — GNU Lesser General Public License (LGPL) version 2.1 or later
   - Copyright © The FFmpeg contributors
   - Website: https://ffmpeg.org/
   - Under the terms of LGPL v2.1+, you are entitled to obtain the complete FFmpeg source code when using this software.

2. **libplacebo** — GNU Lesser General Public License (LGPL) version 2.1 or later
   - Website: https://code.videolan.org/videolan/libplacebo
   - Under the terms of LGPL v2.1+, you are entitled to obtain the complete libplacebo source code when using this software.

3. **SDL3 & SDL3_ttf** — zlib License
   - Copyright © 1997–2025 Sam Lantinga <slouken@libsdl.org>
   - Website: https://libsdl.org/
   - Free to use, modify, and redistribute, provided the origin is not misrepresented.

4. **spdlog** — MIT License
   - Copyright © 2016 Gabi Melman
   - Website: https://github.com/gabime/spdlog
   - Free to use, modify, and redistribute.

5. **CLI11** — BSD-3-Clause License
   - Copyright © 2017–2025 University of Cincinnati
   - Developed by Henry Schreiner, supported by NSF AWARD 1414736
   - Website: https://github.com/CLIUtils/CLI11
   - Free to use, modify, and redistribute.

## Optional Components

- **Blackmagic Desktop Video SDK** — Proprietary SDK (optional, disabled by default; `EYEQ_ENABLE_DECKLINK=OFF`)
  - Website: https://www.blackmagicdesign.com/support/family/capture-and-playback
  - Not bundled in this repository or in default pre-built binaries. Only linked when explicitly enabled by the user at build time with `-DEYEQ_ENABLE_DECKLINK=ON`.
