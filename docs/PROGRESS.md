# Build progress

## Phase 0 — Foundation

- **Done:** Created the C++20 CMake/Ninja foundation, dev/release/asan/tsan
  configure/build/test presets, a pinned vcpkg baseline, format/lint settings,
  a standard-library-only foundation test, repository docs, and GCC/Clang CI.
  The dev and release presets both configure, build, and pass their test with
  MSYS2 GCC 16.2.0 on Windows. The CI workflow defines GCC and Clang jobs and
  an ASan/UBSan job on Ubuntu.
- **Next:** Phase 1 — implement and test the independent core library, then CLI.
- **Known issues:** The CI workflow has not been run on a hosted GitHub runner.
  The local MinGW distribution lacks ASan/UBSan/TSan runtimes, so those presets
  cannot link locally; the workflow runs ASan/UBSan on Linux. vcpkg is not
  installed locally, and Phase 0 has no third-party dependencies.
