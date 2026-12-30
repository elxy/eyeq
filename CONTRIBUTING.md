# Contributing to EyeQ

Thank you for your interest in contributing to EyeQ!

## Building Locally

See [docs/INSTALL.md](./docs/INSTALL.md) ([中文](./docs/INSTALL_zh.md)) for dependency installation and build instructions on macOS, Linux, and Windows (MSYS2).

Quick build with CPU tests enabled:

```sh
cmake -B build -S . \
  -DEYEQ_BUILD_DECKLINK_TESTS=ON \
  -DEYEQ_BUILD_PLAYER_TESTS=ON
cmake --build build --parallel
ctest --test-dir build --output-on-failure
```

> **Note:** On Windows (MSYS2), omit `-DEYEQ_BUILD_PLAYER_TESTS=ON` (that test uses POSIX `dlfcn` symbol interposition).

For GPU offscreen rendering tests (`EYEQ_BUILD_DISPLAY_GPU_TESTS`, `EYEQ_BUILD_DECKLINK_GPU_TESTS`) and DeckLink SDK tests, see [tests/README.md](./tests/README.md).

## Coding Style & Conventions

- **Standard**: C++17.
- **Formatting**: Follows [.clang-format](./.clang-format) (LLVM-based, 120-column limit). Run `./scripts/format.sh` before committing; CI checks `./scripts/format.sh --check`.
- **Comments**: Keep all source code comments and `.github/workflows/` YAML comments in **English**.
- **CLI Options**: Use kebab-case for multi-word flags (e.g. `--target-display-nits`).
- **Logging**:
  - `INFO`: user-initiated options or interactive actions
  - `DEBUG`: low-level diagnostic details
  - `TRACE`: per-frame details (`SPDLOG_LOGGER_TRACE` for developer tracing)
- **Documentation Sync**: Any change to CLI options, keyboard shortcuts, or user-facing behavior must update both [README.md](./README.md) and [docs/README_zh.md](./docs/README_zh.md).
  - In Chinese docs, omit spaces between Chinese characters and Latin letters/digits/inline code (e.g. `使用FFmpeg`, `默认1000`, `如\`--debug\``).
- **Tests**:
  - Place automated tests under `tests/`, gated behind CMake options that default to `OFF`.
  - Never add automated tests that write to or enable output on a real hardware DeckLink device.

## Pull Request Process

1. Fork the repository and create a branch from `main`.
2. Make focused, well-scoped commits.
3. Run `./scripts/format.sh --check` and the relevant `ctest` suites.
4. Open a pull request describing the motivation, changes, and verification performed.

## License

By contributing, you agree that your contributions will be licensed under the project's license ([LGPL-2.1-or-later](./LICENSE)).
