# Benchmarks

## Local release run

Measured with the Google Benchmark executable built using CMake `release`,
MSYS2 GCC 16.2.0, libsodium 1.0.22, zlib 1.4, and libpng 1.6.59 on a Windows
host reporting 12 logical CPUs at 2.496 GHz. The local run used
`--benchmark_min_time=1s` and one repetition; values are single-run results,
not a multi-machine comparison.

The payload benchmarks use a 512×512 generated cover and a 16 KiB
pseudorandom file. They include Argon2id interactive key derivation,
compression selection, placement generation, and XChaCha20-Poly1305. The
reported rates are therefore end-to-end payload rates, not just memory-copy
throughput.

| Placement | Bits/channel | Encode (MiB/s) | Decode (MiB/s) |
| --- | ---: | ---: | ---: |
| Sequential | 1 | 0.171 | 0.161 |
| Sequential | 2 | 0.160 | 0.165 |
| Sequential | 4 | 0.165 | 0.169 |
| Randomized | 1 | 0.133 | 0.118 |
| Randomized | 2 | 0.128 | 0.130 |
| Randomized | 4 | 0.132 | 0.136 |
| Adaptive | 1 | 0.071 | 0.071 |
| Adaptive | 2 | 0.071 | 0.069 |
| Adaptive | 4 | 0.074 | 0.071 |

With the same release build, the standalone LSB channel codec measured
160.9/256.0/500.0 MiB/s for 1/2/4 bits per channel respectively. Placement-map
construction measured 448 MiB/s sequential, 36 MiB/s randomized, and
6.86 MiB/s adaptive on this generated 256×256 image. Adaptive sorting is
expectedly more expensive.

## Image quality sample

The CLI encoded a generated 64×64 BMP using sequential 1-bit embedding. The
`quality` command measured **61.7583 dB PSNR** and **0.999954 SSIM**. This is a
small synthetic test image, not a representative photographic corpus.

## Reproduce

```sh
cmake --preset release
cmake --build --preset release --target stegovault_bench
build/release/stegovault_bench --benchmark_filter='BM_Payload.*' --benchmark_min_time=1s
```

Re-run on the target machine before making performance claims. Argon2 settings
are intentionally security-oriented and dominate these small-payload
measurements.
