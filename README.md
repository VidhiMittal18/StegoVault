# StegoVault

StegoVault is a planned C++20 image-steganography toolkit and service. Its
approved specification describes encrypted payloads in BMP/PNG images, a
standalone C++ core, an API, a browser client, and a separately deployed
steganalysis detector.

> **Status:** Phase 0 foundation is implemented. Encoding, decoding, API,
> authentication, frontend, Docker stack, and detector are not implemented yet.
> Do not use this repository to protect sensitive data until the cryptographic
> implementation and its review are complete.

## Build the foundation

Prerequisites: CMake 3.25 or newer, Ninja, and a GCC or Clang toolchain with
C++20 support. The current Phase 0 test has no third-party dependencies.
Later phases will use the pinned vcpkg manifest; install vcpkg and set
`VCPKG_ROOT` before configuring those phases.

On Windows, use a GCC/Clang distribution with its matching runtime and linker
(for example, MSYS2 UCRT64 GCC); `clang++` targeting MSVC also requires Visual
Studio C++ Build Tools and a Windows SDK. The ASan/UBSan and TSan presets target
GCC/Clang runtimes that provide those sanitizer libraries; Linux CI exercises
them.

```sh
cmake --preset dev
cmake --build --preset dev
ctest --preset dev
```

Equivalent presets are available for `release`, `asan` (ASan + UBSan), and
`tsan`. The project intentionally rejects unsupported compiler families.

## Repository map

- `core/` — independent steganography library (implementation begins in Phase 1)
- `cli/`, `api/`, `web/` — application layers (later phases)
- `detector/` — model training and service (later phases)
- `deploy/` — container and deployment assets (later phases)
- `docs/` — architecture, decisions, progress, and security documentation

## Security limitations

Steganography is not encryption. It does not prevent detection, and simple LSB
embedding can be statistically detectable. The planned payload encryption is a
separate protection layer. Never embed a secret into a third-party image without
permission, and do not treat unimplemented security features as available.

See the approved `.azure/project-plan.md` for the full scope and phase criteria.
