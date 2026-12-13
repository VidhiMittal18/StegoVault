# Architecture

## Implemented foundation (Phases 0–1)

`core/` builds as `StegoVault::core`, a C++20 library with no network, database,
or framework dependencies. It contains BMP/PNG codecs, image storage and
validation, an LSB channel codec, placement strategies, payload framing,
libsodium cryptography, zlib compression, and quality metrics.

`cli/` is a thin CLI11 executable over the core. File I/O is handled by the
image/CLI layers; placement and payload logic operate on images and spans.

The version-1 payload header occupies the first 512 RGB channel bytes at one
bit per channel. The encrypted body begins after that reserved area. Its
placement and bit depth are declared in the header. Adaptive placement computes
neighborhood gradients from channel values with the selected low-order payload
bits masked, so embedding cannot change the decoder's reconstructed ordering.

## API layer (Phase 2)

`api/` builds a Drogon HTTP executable above the core. It hosts the local
registration/login/session endpoints, authenticates protected routes with
RS256 access tokens, stores users and hashed refresh-token families in
PostgreSQL, and runs versioned SQL migrations at startup. Multipart uploads are
bounded and staged in per-request temporary directories; image operations
delegate to `StegoVault::core`.

## Later layers

Redis, Google OIDC, a React client, a separately served detector, and a
Caddy/Compose deployment remain planned. They must stay separate layers above
the network-independent core.
