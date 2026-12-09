# Decisions and deviations

## Phase 0

- The approved plan does not include an explicit `Status: Approved` metadata row.
  The caller supplied it as the approved specification, so implementation is
  proceeding against that document without changing it.
- The Phase 0 test target uses only the C++ standard library so a foundation
  build does not download the full application dependency graph. vcpkg
  manifest mode is wired into the presets and will be activated when `VCPKG_ROOT`
  points to an installed checkout.
- The local toolchain may not have CMake, Ninja, or a C++20 compiler installed.
  CI installs/uses a supported toolchain; local verification limitations are
  tracked in `docs/PROGRESS.md`.
- The Windows MinGW package used for local verification does not ship the
  sanitizer runtimes. Sanitizer presets remain in the project for supported
  GCC/Clang environments and are exercised by the Linux CI job.
- The specification requests C++20 and `std::expected`, which is standardized
  in C++23. If that API is used before the project can require C++23, use a
  C++20-compatible result abstraction and document it.
