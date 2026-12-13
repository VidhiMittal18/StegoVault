# Decisions and deviations

## Phase 0

- The approved plan does not include an explicit `Status: Approved` metadata row.
  The caller supplied it as the approved specification, so implementation is
  proceeding against that document without changing it.
- The Phase 0 test target uses only the C++ standard library so a foundation
  build does not download the full application dependency graph. vcpkg
  manifest mode is wired into the presets and will be activated when `VCPKG_ROOT`
  points to an installed checkout.
- The local environment initially exposed only GCC 6.3 and no CMake/Ninja.
  CMake/Ninja, LLVM, and MSYS2 GCC 16.2 were installed for local validation;
  results are listed in `docs/PROGRESS.md`.
- The Windows MinGW package used for local verification does not ship the
  sanitizer runtimes. Sanitizer presets remain in the project for supported
  GCC/Clang environments and are exercised by the Linux CI job.
- The specification requests C++20 and `std::expected`, which is standardized
  in C++23. If that API is used before the project can require C++23, use a
  C++20-compatible result abstraction and document it.

## Phase 1

- The first Windows MinGW package attempt used the 2024 vcpkg baseline and
  failed on an upstream Google Benchmark warning and removed MSYS2 package
  URLs. The vcpkg baseline was updated to pinned commit
  `cdf9806d2285c3a1894247ee2f53172f75f315e8`; the Windows toolchain now uses
  `x64-mingw-dynamic` for both target and host. The full manifest, including
  Google Benchmark, installed and built successfully with that revision.
- Adaptive placement masks every bit modified by the selected bits-per-channel
  mode. This is the upper seven bits for 1-bit embedding and masks additional
  low bits for 2-/4-bit embedding so the decoder rebuilds the exact cost map.

## Phase 2

- Drogon multipart uploads are parsed with `MultiPartParser` in each upload
  route; files and form fields are read from that parsed request rather than
  from `HttpRequest`, which does not expose multipart files directly.
- The API and auth unit targets build and pass locally, but the planned
  PostgreSQL-backed HTTP integration cannot be run in this environment because
  PostgreSQL and Docker are unavailable. Keep this acceptance check open until
  `api/tests/integration.py` passes against a real PostgreSQL service.
