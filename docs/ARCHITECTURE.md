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

## Planned layers

The approved specification describes a Drogon API, PostgreSQL, Redis, a React
client, a separately served detector, and a Caddy/Compose deployment. Those
components are not implemented yet; they must remain layers above the
network-independent core.
