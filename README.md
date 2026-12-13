# StegoVault

StegoVault is a C++20 steganography toolkit for hiding encrypted files in
24-bit BMP and 8-bit RGB/RGBA PNG images. The independent `libstego` core
implements image I/O, LSB payload encoding, keyed placement, authenticated
encryption, compression, and image-quality metrics. A CLI exercises the core.

> **Status:** Phases 0 and 1 are implemented and locally verified. Phase 2's
> API and local-auth code builds, and all registered tests pass; its
> PostgreSQL-backed HTTP acceptance journey is still unverified because this
> environment has no PostgreSQL server or Docker. The web client, deployment,
> and detector phases remain planned.
> Hosted CI and the planned security review have not completed; do not rely on
> this project for sensitive data until they have.

## Build and test

Prerequisites: CMake 3.25+, Ninja, GCC/Clang with C++20 support, Python 3 for the
CLI smoke test, and vcpkg. `vcpkg.json` pins the vcpkg baseline and dependencies.
Install/bootstrap that revision and set `VCPKG_ROOT` before configuring. The
manifest includes Drogon with PostgreSQL support and OpenSSL for RS256 JWTs.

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

## API

The API listens on `0.0.0.0:8080` by default and requires an existing
PostgreSQL database. It applies sorted `api/migrations/*.sql` files at startup.
Configure it with `STEGOVAULT_DB_HOST`, `STEGOVAULT_DB_PORT`,
`STEGOVAULT_DB_NAME`, `STEGOVAULT_DB_USER`, `STEGOVAULT_DB_PASSWORD`,
`STEGOVAULT_HTTP_PORT`, `STEGOVAULT_JWT_ISSUER`,
`STEGOVAULT_JWT_AUDIENCE`, `STEGOVAULT_JWT_KEY_ID`,
`STEGOVAULT_JWT_PRIVATE_KEY_FILE`, and `STEGOVAULT_JWT_PUBLIC_KEY_FILE`.
The database password and RSA keys are read from environment variables or
key-file paths, not committed to the repository. Generate an RSA 2048-bit key
pair with OpenSSL; keep the private key secret.

Implemented routes under `/api/v1` are `POST /auth/register`,
`POST /auth/login`, `POST /auth/refresh`, `POST /auth/logout`, `GET /me`,
`POST /encode`, `POST /decode`, `POST /capacity`, `POST /quality`,
`GET /health`, and `GET /ready`. Authenticated requests use
`Authorization: Bearer <access token>`. Refresh credentials are issued only
as a `Secure`, `HttpOnly`,
`SameSite=Strict` cookie. Image/file endpoints use multipart form uploads,
enforce 10 MB image and 5 MB secret-file limits, and process uploads in a
per-request temporary directory that is removed on exit. The API supports
BMP/PNG and uses the existing core for encode/decode and image metrics.

Run the local auth unit tests with `ctest --test-dir build/dev -R api_auth`.
For HTTP/PostgreSQL integration checks, start the API and PostgreSQL, then run
`python api/tests/integration.py` (or set `STEGOVAULT_API_URL`). Integration
checks are not part of CTest because they require external services.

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
- `api/` — Drogon routes, local auth, PostgreSQL migrations, and tests
- `web/`, `detector/`, `deploy/` — later approved-plan phases
- `docs/` — architecture, decisions, progress, threat model, measurements
- `.azure/project-plan.md` — approved scope and phase criteria
