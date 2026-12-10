# Threat model

## Current scope

Implemented input surfaces are BMP/PNG file parsing, payload parsing, CLI
password entry, and encrypted payload processing.

Mitigations include strict BMP bounds checks, PNG signature/IHDR/dimension
validation, a 512 MiB decoded-channel limit, decompressed-length limits,
authenticated encryption, non-echo TTY password input, local password-file
support (never a password CLI argument), and parser fuzz targets.

The current local verification has not run the five-minute libFuzzer jobs or
hosted sanitizer CI. These controls are not a substitute for a security review.

## Known residual risks

- BMP/PNG parsers and libpng/zlib remain attack surface; fuzzing and dependency
  updates are required.
- LSB steganography is detectable and provides no traffic-flow concealment.
- The CLI accepts local password files; their filesystem permissions and
  lifecycle are the user's responsibility.
- The API, login/token handling, rate limits, upload endpoints, secrets
  management, and deployment controls are not implemented. Do not expose a
  network service or claim those protections.
- No long-term result storage or background jobs exist in the current core/CLI.
