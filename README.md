# StegoVault

StegoVault is a C++20 steganography toolkit for hiding encrypted files in
24-bit BMP and 8-bit RGB/RGBA PNG images. The independent `libstego` core
implements image I/O, LSB payload encoding, keyed placement, authenticated
encryption, compression, and image-quality metrics. A CLI exercises the core.

> **Status:** Phases 0 and 1 are implemented and locally verified with GCC and
> vcpkg. The API, authentication, web client, Docker deployment, and detector
> remain planned. This project has not completed hosted CI or the planned
> security review; do not rely on it for sensitive data until those are done.

## Build and test

Prerequisites: CMake 3.25+, Ninja, GCC/Clang with C++20 support, Python 3 for the
CLI smoke test, and vcpkg. `vcpkg.json` pins the vcpkg baseline and dependencies.
Install/bootstrap that revision and set `VCPKG_ROOT` before configuring.

```sh
cmake --preset dev
cmake --build --preset dev
ctest --preset dev
```

The Windows preset selects the vcpkg `x64-mingw-dynamic` target and host
triplets. Use MSYS2 UCRT64 GCC or a compatible MinGW Clang distribution. On
Linux, the default vcpkg triplet is used. The CMake presets also include
`release`, `asan` (ASan + UBSan), and `tsan`.

Google Benchmark is built by default. To explicitly disable it:

```sh
cmake --preset release -DSTEGOVAULT_BUILD_BENCHMARKS=OFF
```

To use already-installed system packages instead of vcpkg for local
experimentation, set `STEGOVAULT_USE_SYSTEM_DEPENDENCIES=ON` and provide
`CMAKE_PREFIX_PATH`; CI and normal builds use the pinned vcpkg manifest.

## CLI

Passwords are prompted on a TTY without echo. For automation, use a local
password file (never commit it or pass passwords as command-line arguments).

```text
stegovault encode   -i cover.png -f secret.bin -o stego.png --placement adaptive --bits 1
stegovault decode   -i stego.png -o outdir
stegovault capacity -i cover.bmp
stegovault quality  -a cover.bmp -b stego.bmp
stegovault diff     -a cover.bmp -b stego.bmp -o heatmap.png
```

Use `--password-file <path>` on `encode` and `decode` for non-interactive use.
Only BMP and PNG are accepted; JPEG and other formats are rejected by image
magic. The CLI smoke test performs BMP→PNG encode/decode and PNG→BMP
encode/decode, then exercises capacity, quality, and diff commands.

## Core properties

- 24-bit uncompressed BMP reader/writer, including row padding and either row
  orientation; 8-bit RGB/RGBA PNG support, preserving alpha unchanged.
- Payload version 1: fixed 64-byte big-endian header embedded at 1 bit/channel;
  body uses sequential, ChaCha20-keyed randomized, or adaptive placement at 1,
  2, or 4 bits/channel.
- Argon2id password-based key derivation, HKDF-style libsodium subkeys, and
  XChaCha20-Poly1305 authenticated encryption with the header as associated
  data. zlib compression is used only when it reduces payload size.
- PSNR, grayscale-window SSIM, and a per-pixel difference map.
- Core depends only on image, crypto, and compression libraries—not on network,
  database, or web-framework components.

## Security limitations

Steganography is not encryption and does not guarantee that a payload is
undetectable. LSB embedding can be statistically detected; adaptive placement
is a heuristic, not a proof of evasion. Encryption protects payload
confidentiality and integrity but cannot conceal the fact that an image was
modified. Use only images you have permission to alter.

## Repository map

- `core/` — `libstego`, unit/property tests, fuzz targets, benchmarks
- `cli/` — command-line application
- `api/`, `web/`, `detector/`, `deploy/` — later approved-plan phases
- `docs/` — architecture, decisions, progress, threat model, measurements
- `.azure/project-plan.md` — approved scope and phase criteria
