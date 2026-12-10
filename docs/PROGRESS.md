# Build progress

## Phase 0 — Foundation

- **Done:** C++20 CMake/Ninja project, `dev`/`release`/`asan`/`tsan` presets,
  pinned vcpkg manifest, format/lint settings, foundation test, repository docs,
  and GCC/Clang GitHub Actions workflow.
- **Verified locally:** Windows GCC 16.2.0 with the pinned vcpkg baseline:
  `cmake --preset dev`, `cmake --build --preset dev`, and
  `ctest --preset dev` all passed.
- **Still unverified:** Hosted GitHub Actions has not run from this workspace.

## Phase 1 — Core library and CLI

- **Implemented:** BMP (24-bit, row padding, bottom-up/top-down), PNG
  (8-bit RGB/RGBA with alpha preservation), span-based LSB codec, sequential
  and ChaCha20-keyed randomized placement, adaptive texture placement,
  version-1 payload header, zlib compression, Argon2id key derivation,
  XChaCha20-Poly1305 authenticated encryption, PSNR/SSIM/diff map, CLI
  encode/decode/capacity/quality/diff, Google Benchmark targets, and BMP/header
  libFuzzer targets.
- **Verified locally:** vcpkg-backed GCC `dev` and `release` builds and CTest;
  100,000 placement/bit-depth property round trips; 1,000 adaptive-map
  invariance checks; malformed BMP/PNG and crypto-negative tests; BMP↔PNG CLI
  journeys and command smoke tests. Release CTest passed all 3 registered
  tests. Release benchmark results and a generated-image PSNR/SSIM sample are
  recorded in `docs/BENCHMARKS.md`.
- **Next:** Run the Linux Clang sanitizer and five-minute libFuzzer jobs (CI is
  configured for them), then continue to Phase 2 API/database/local auth.
- **Known issues:** This WSL Linux environment is being prepared for local
  sanitizer/fuzzer verification. Hosted CI has not yet been triggered. API,
  authentication, frontend, Docker, and detector phases remain unimplemented.

## Commands verified

- `cmake --preset dev`
- `cmake --build --preset dev --parallel 8`
- `ctest --preset dev`
- `cmake --preset release`
- `cmake --build --preset release --parallel 8`
- `ctest --preset release`
- `build/release/stegovault_bench.exe --benchmark_filter='BM_Payload.*' --benchmark_min_time=1s`
