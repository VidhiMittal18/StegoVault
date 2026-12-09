# StegoVault: Agent Build Plan

A complete spec for an AI coding agent to build **StegoVault**: a C++20 steganography service with Google login, custom JWT auth, a Docker-first deployment, and an AI steganalysis detector.

## 0. Instructions to the agent

- Build in the phase order in section 8. Finish each phase's **acceptance criteria** before starting the next.
- Commit after every task with a conventional message (`feat:`, `fix:`, `test:`, `chore:`, `docs:`).
- Never hardcode secrets. Never log passwords, tokens, payloads or keys.
- Prefer the simplest choice in section 3 over anything fancier. If a choice blocks you for more than one attempt, use the listed **fallback** and record the decision in `docs/DECISIONS.md`.
- Write tests with the code, not after. A phase is not done if its tests are not green.
- Keep the C++ core a standalone library with **no network, DB or framework dependencies**. Servers are thin layers on top.
- At the end of each phase, update `README.md` and `docs/PROGRESS.md` (done / next / known issues).
- Ask the human only when a decision needs an account or credential (Google OAuth client, VPS, domain). Otherwise decide and document.

## 1. Goal

Showcase, in one repository:

1. Strong **modern C++** (RAII, templates, `std::span`, `std::expected`, `constexpr`, sanitizers, tests, benchmarks).
2. **Auth done properly**: Google OIDC sign-in plus your own JWT access/refresh system with rotation, reuse detection and revocation.
3. **Docker skills**: multi-stage non-root images, Compose profiles, healthchecks, secrets, networks, CI image scanning, deployed behind HTTPS.
4. **AI**: a CNN steganalysis detector, plus an adversarial loop where adaptive embedding is measured against the detector.

Target audience is a recruiter or interviewer reading the README and watching a 2-minute demo, so every feature needs a measurable proof (numbers, graphs, screenshots).

## 2. Scope

**In scope**

- Hide an encrypted, compressed file inside a 24-bit BMP or PNG, and extract it back.
- Password-protected payloads (authenticated encryption).
- Capacity check, PSNR/SSIM quality report, diff heatmap.
- REST API, React frontend, Postgres, Redis, detector service.
- Local email/password login and Google login, both issuing the same JWTs.
- Roles (user, admin), rate limiting, audit log, metrics.

**Out of scope (do not build)**

- JPEG embedding (lossy compression destroys LSB data; reject JPEG uploads with a clear error).
- Kubernetes, microservice mesh, mobile apps, payments.
- Video or audio steganography.

## 3. Fixed technology choices

| Area | Choice | Fallback |
| --- | --- | --- |
| Language / build | C++20, CMake >= 3.25, Ninja | none |
| Packages | vcpkg (manifest mode, pinned baseline) | Conan |
| Compiler | GCC 13 (Linux), Clang for clang-tidy | none |
| Web framework | Drogon | Crow |
| JWT | jwt-cpp (RS256) | hand-rolled with OpenSSL |
| Crypto | libsodium (Argon2id, XChaCha20-Poly1305, KDF) | none |
| Compression | zlib | zstd |
| Image I/O | own BMP parser, libpng for PNG | stb\_image\_write |
| HTTP client | libcurl (Google token + JWKS fetch) | Drogon HttpClient |
| DB | PostgreSQL 16 via Drogon ORM or libpqxx, SQL migrations | none |
| Cache | Redis 7 (hiredis / Drogon Redis client) | none |
| Tests | GoogleTest, Google Benchmark, RapidCheck (property tests) | Catch2 |
| CLI | CLI11 | none |
| Frontend | React 18 + Vite + TypeScript, TanStack Query, plain CSS or Tailwind | none |
| Detector train | Python 3.11, PyTorch, export ONNX | none |
| Detector serve | FastAPI + onnxruntime in its own container (phase 7) | ONNX Runtime C++ (stretch) |
| Proxy | Caddy (automatic HTTPS) | Nginx |
| Observability | Prometheus metrics at `/metrics`, optional Grafana | none |
| CI | GitHub Actions, Trivy, GHCR | none |

## 4. Architecture

```
Browser (React)
   |  HTTPS
Caddy  (only public service, ports 80/443)
   |-- /        -> frontend (static files)
   |-- /api/*   -> api (Drogon, C++)

api (C++)  -> postgres   (users, refresh tokens, jobs, audit)
           -> redis      (rate limits, access-token blacklist, OIDC state)
           -> detector   (internal HTTP, POST /predict)
           -> libstego   (C++ core library, linked in-process)
           -> Google     (OIDC token exchange + JWKS)

detector (Python FastAPI + onnxruntime)  <- model.onnx
trainer  (Python, offline only, never in the runtime stack)
```

Networks: `edge` (caddy, frontend, api) and `backend` (api, postgres, redis, detector). Postgres, Redis and detector are never reachable from `edge` or the host in the prod profile.

## 5. Repository layout

```
stegovault/
  CMakeLists.txt  CMakePresets.json  vcpkg.json
  core/                       # libstego, no external services
    include/stego/
      bmp.hpp png.hpp image.hpp
      lsb_codec.hpp placement.hpp adaptive.hpp
      payload.hpp crypto.hpp compress.hpp
      metrics.hpp errors.hpp
    src/
    tests/
    bench/
  cli/                        # stegovault CLI (CLI11)
  api/                        # Drogon server
    src/ controllers/ filters/ services/ repos/ util/
    migrations/               # numbered .sql files
    tests/                    # unit + integration
  detector/
    service/                  # FastAPI app + Dockerfile
    training/                 # dataset gen, model, train, export, eval
  web/                        # React app
  deploy/
    docker/                   # Dockerfiles
    caddy/Caddyfile
    compose.yaml  compose.dev.yaml  compose.prod.yaml
    secrets/README.md         # how to create secrets, never commit them
  .github/workflows/
  docs/
    ARCHITECTURE.md  AUTH.md  THREAT_MODEL.md
    DECISIONS.md  PROGRESS.md  BENCHMARKS.md  API.md
  scripts/                    # gen-keys.sh, seed-dev.sh, loadtest/
  README.md
```

## 6. Core library spec (`libstego`)

### 6.1 Image handling

- `BmpImage`: parse and write 24-bit uncompressed BMP. Validate signature, header sizes, bit depth = 24, no compression, dimensions sane (max 16384 x 16384). **Handle row padding** (rows are padded to 4-byte multiples) and bottom-up row order. Never trust header fields: bounds-check every read.
- `PngImage`: read and write 8-bit RGB (convert RGBA by preserving alpha untouched). Use libpng with RAII wrappers.
- Common interface `Image` exposing a `std::span<uint8_t>` over pixel channel bytes plus width, height, and a `save(path)` / `encode_to_bytes()`.
- Reject JPEG and anything else with `ErrorCode::UnsupportedFormat`.

### 6.2 Error handling

- Use `std::expected<T, Error>` with an `Error { code, message }`. No exceptions across the public API. No raw `new` or `delete`. No `FILE*`.

### 6.3 LSB codec

- `template <int BitsPerChannel> class LsbCodec` with `static_assert(BitsPerChannel is 1, 2 or 4)`.
- `embed(span<uint8_t> pixels, span<const uint8_t> data, const Placement&)` and `extract(...)`.
- `constexpr` capacity helper: `capacity_bytes(num_channel_bytes, bits)` minus fixed header overhead.
- Operates on spans only. No file I/O inside the codec.

### 6.4 Placement strategies (an enum plus a strategy interface)

1. `Sequential`: channel bytes in order (baseline, easily detected).
2. `Randomized`: Fisher-Yates permutation of channel indices seeded by the key-derived seed (use a stable PRNG such as ChaCha20-based stream from libsodium so it is identical across platforms and compilers; do **not** use `std::mt19937` with `std::shuffle`, its output is implementation-defined).
3. `Adaptive`: cost map computed from the cover image, embed in the lowest-cost (most textured) positions first.

**Adaptive invariant (critical):** the cost map must be computed from data the embedding does not change, so the decoder rebuilds the identical map. Compute local variance or gradient magnitude over each pixel neighborhood using only the **upper 7 bits** of each channel (mask off the LSB before computing). Sort positions by (cost desc, then keyed-hash tiebreak). Add a test that encode then decode works on 1000 random images in adaptive mode.

### 6.5 Payload container format (version 1)

The header is always embedded **sequentially from the first channel bytes at 1 bit per channel** so the decoder can read it before knowing the parameters. The body then uses the placement and bits-per-channel declared in the header, on the remaining positions.

```
Header (fixed 64 bytes, big-endian)
  magic        4   "SVLT"
  version      1   = 1
  flags        1   bit0 compressed, bit1 encrypted, bit2 reserved
  placement    1   0 sequential, 1 randomized, 2 adaptive
  bits         1   bits per channel for body (1,2,4)
  salt        16   Argon2id salt
  nonce       24   XChaCha20 nonce
  body_len     4   length of ciphertext incl. tag
  orig_len     4   uncompressed plaintext length
  reserved     8   zero
Body
  AEAD ciphertext of [filename_len u16][filename][file bytes]
  (compressed with zlib first if flag set). Header bytes are the AEAD associated data.
```

- If the image has fewer positions than header + body requires, fail with `ErrorCode::InsufficientCapacity` and report the exact numbers.
- Wrong magic gives `NotAStegoImage`. Wrong password or tampering gives `AuthenticationFailed` (do not distinguish the two to callers).

### 6.6 Crypto

- Key derivation: `crypto_pwhash` Argon2id (libsodium `INTERACTIVE` limits by default, `MODERATE` configurable), 16-byte random salt, 32-byte key.
- Derive sub-keys with `crypto_kdf_derive_from_key`: subkey 1 for AEAD, subkey 2 for the placement PRNG seed.
- AEAD: `crypto_aead_xchacha20poly1305_ietf_*`, random 24-byte nonce, header as AD.
- Zero sensitive buffers with `sodium_memzero`. Wrap keys in an RAII `SecureBuffer` using `sodium_malloc`.

### 6.7 Quality metrics

- `psnr(a, b)`, `ssim(a, b)` (grayscale 8x8 windows is fine), `diff_map(a, b)` returning per-pixel changed flags for the heatmap.

### 6.8 Core tests and benchmarks

- Unit tests for every module including malformed BMP/PNG inputs (truncated, wrong bit depth, huge dimensions, negative height).
- **Round-trip property test**: random payloads (0 to capacity bytes), random images, all placements, all bit depths: decode(encode(x)) == x. Run 100k iterations in CI, 1M locally.
- Negative tests: wrong password, flipped bit anywhere in the image header region or body, truncated image.
- Sanitizers: ASan + UBSan in CI. TSan for the API.
- Benchmarks (Google Benchmark): MB/s encode and decode per placement and bit depth, Argon2 time. Record results in `docs/BENCHMARKS.md`.
- Fuzz target (libFuzzer) for the BMP parser and payload parser.

## 7. CLI spec

```
stegovault encode  -i cover.(bmp|png) -f secret.bin -o out.(bmp|png) [-p] [--placement seq|rand|adaptive] [--bits 1|2|4]
stegovault decode  -i stego.(bmp|png) -o outdir [-p]
stegovault capacity -i image [--bits N]
stegovault quality  -a original -b stego        # PSNR, SSIM
stegovault diff     -a original -b stego -o heatmap.png
```

- Password read from a TTY prompt without echo (or `--password-file`). Never accept the password as a plain CLI argument.
- Validate all arguments with clear errors and nonzero exit codes. Add CLI end-to-end tests run from ctest.

## 8. Phased plan with acceptance criteria

### Phase 0: Foundation (day 1-2)

**Tasks:** repo skeleton, CMake presets (`dev`, `release`, `asan`, `tsan`), vcpkg manifest, clang-format and clang-tidy configs, GitHub Actions workflow that builds and runs tests, empty test. **Acceptance:** fresh clone builds with one command (`cmake --preset dev && cmake --build --preset dev && ctest`), CI green.

### Phase 1: Core library (week 1-2)

**Tasks:** BMP then PNG, errors, LSB codec, sequential placement, payload framing, compression, crypto, randomized placement, quality metrics, CLI, tests, benchmarks. **Acceptance:**

- CLI encodes and decodes BMP and PNG end to end.
- Property test passes 100k iterations, sanitizers clean.
- Malformed-input tests and libFuzzer target run 5 minutes with no crashes.
- PSNR above 50 dB at 1 bit per channel on a sample photo.
- `docs/BENCHMARKS.md` has encode/decode MB/s.

### Phase 2: API + database + local auth (week 3)

**Tasks:** Drogon app, config via env vars, migrations runner, users table, register and login (Argon2id password hashes via libsodium `crypto_pwhash_str`), RS256 access tokens, refresh tokens with rotation, `/encode`, `/decode`, `/capacity`, `/quality`, `/health`, input validation, upload limits, structured JSON logging, request IDs. **Acceptance:** integration tests (against a real Postgres in Docker) cover register, login, refresh, protected endpoints rejecting missing, expired, and tampered tokens. Encode then decode via HTTP round-trips.

### Phase 3: Google OIDC + Redis + hardening (week 4)

**Tasks:** Google login flow (section 10), Redis rate limiting, access-token blacklist, refresh reuse detection, RBAC filter, CSRF protection, audit log, security headers, `/metrics`. **Acceptance:** all auth scenarios in `docs/AUTH.md` have automated tests (Google exchange is tested with a mocked Google server). Rate limit returns 429 with `Retry-After`. Reusing a rotated refresh token revokes the whole family.

### Phase 4: Docker and CI/CD (week 5)

**Tasks:** section 11 in full, compose stack, secrets, healthchecks, CI image build + Trivy scan + GHCR push, deployment to a VPS with a real domain and HTTPS. **Acceptance:** `docker compose --profile prod up` from a clean clone works, API image under 100 MB, runs as non-root with read-only rootfs, Trivy shows 0 critical vulnerabilities, live HTTPS URL responds.

### Phase 5: Detector model (week 4-6, parallel)

**Tasks:** section 12 training pipeline, metrics, ONNX export. **Acceptance:** `detector/training/README.md` reproduces training in one command, `model.onnx` plus `eval.json` (accuracy, AUC) committed or attached to a GitHub release.

### Phase 6: Detector service + `/analyze` (week 6)

**Tasks:** FastAPI service wrapping onnxruntime, `POST /predict`, Docker image, API `/analyze` endpoint with JWT, jobs table updates, Compose integration with resource limits and healthcheck. **Acceptance:** `/analyze` returns `{stego_probability, verdict, model_version}` in under 500 ms for a 1 MP image on CPU. If the detector is down, the API returns 503 and everything else keeps working.

### Phase 7: Adaptive embedding + adversarial evaluation (week 6-7)

**Tasks:** adaptive placement in the core, evaluation script that generates stego sets in each mode at several payload sizes (payload as a percent of capacity: 5, 10, 25, 50), runs the detector, writes results. **Acceptance:** `docs/BENCHMARKS.md` contains a table and ROC/accuracy chart of detector performance for sequential vs randomized vs adaptive. Report honestly whatever the numbers are.

### Phase 8: Frontend (week 7)

**Tasks:** section 13. **Acceptance:** full user journey works against the Compose stack, Playwright smoke test passes in CI.

### Phase 9: Polish (week 8)

**Tasks:** load tests, README, diagrams, demo GIF/video script, threat model, final cleanups. **Acceptance:** section 16 checklist fully ticked.

## 9. API specification

Base path `/api/v1`. JSON unless noted. Errors: `{ "error": { "code": "STRING", "message": "...", "request_id": "..." } }`.

| Method | Path | Auth | Purpose |
| --- | --- | --- | --- |
| POST | /auth/register | none | email + password, returns tokens |
| POST | /auth/login | none | email + password, returns tokens |
| GET | /auth/google/start | none | returns/redirects to Google auth URL (state, PKCE) |
| GET | /auth/google/callback | none | exchanges code, verifies ID token, issues tokens |
| POST | /auth/refresh | refresh cookie + CSRF header | rotates refresh token, returns new access token |
| POST | /auth/logout | access token | revokes refresh family, blacklists access `jti` |
| GET | /me | user | current profile |
| POST | /encode | user | multipart: cover image, secret file, options, password. Returns stego image (small) or `job_id` |
| POST | /decode | user | multipart: stego image, password. Returns file |
| POST | /capacity | user | multipart image, returns capacity per bit depth |
| POST | /quality | user | two images, returns PSNR, SSIM, diff PNG |
| POST | /analyze | user | image, returns detector verdict and probability |
| GET | /jobs/{id} | user | job status and result link |
| GET | /history | user | paginated job history |
| GET | /admin/users | admin | list users |
| PATCH | /admin/users/{id} | admin | change role, disable |
| GET | /health | none | liveness |
| GET | /ready | none | readiness (DB + Redis reachable) |
| GET | /metrics | internal only | Prometheus metrics (not exposed via Caddy) |

**Upload rules:** max 10 MB per image, 5 MB secret file, validate magic bytes (not just extension), allow only BMP and PNG. Files are processed from memory or a per-request temp dir that is deleted in all code paths. Nothing is stored long-term unless the user chooses "save to history" (then store results on a volume with random names, deleted after 7 days).

**Async jobs:** images over 2 MP are processed by a worker pool; the endpoint returns `202` with a `job_id`. Small ones return synchronously.

## 10. Authentication spec

### Tokens

- **Access token:** JWT RS256, 15 min, claims `iss`, `sub` (user id), `aud`, `exp`, `iat`, `jti`, `role`. Held in memory by the frontend only (never localStorage). Sent as `Authorization: Bearer`.
- **Refresh token:** 256-bit random opaque string, 7 days, `HttpOnly; Secure; SameSite=Strict; Path=/api/v1/auth` cookie. Stored **hashed (SHA-256)** in Postgres with `family_id`. Rotated on every use.
- **Reuse detection:** if a refresh token already marked used is presented, revoke the entire family and force re-login; write an audit event.
- Key handling: RSA 2048+ private key mounted as a Docker secret, public key served at `/.well-known/jwks.json`. Include `kid` and support key rotation (two active public keys).
- Verification must pin the algorithm (accept RS256 only), check `iss`, `aud`, `exp`, and the Redis blacklist for `jti`.

### Google login (Authorization Code + PKCE, server-side exchange)

1. `GET /auth/google/start`: generate `state` and PKCE `code_verifier`; store them in Redis (TTL 10 min) keyed by `state`; redirect to Google with scopes `openid email profile`.
2. `GET /auth/google/callback?code&state`: look up and delete `state` (reject if missing); exchange the code for tokens via libcurl using the client secret.
3. **Verify the ID token server-side:** fetch and cache Google's JWKS (respect cache headers), verify RS256 signature, `iss` is `https://accounts.google.com` or `accounts.google.com`, `aud` equals our client ID, `exp` not past, `email_verified` is true.
4. Upsert user by `google_sub` (link to an existing local account only if the verified email matches). Issue our own access + refresh tokens. Redirect to the frontend with the access token delivered via a short-lived one-time code exchange, not in the URL.
5. Google tokens are never stored or forwarded to the browser.

### Other rules

- Passwords: Argon2id via `crypto_pwhash_str`, min length 10, check against a small common-password list.
- Rate limits (Redis sliding window): login 5 per minute per IP+email, general API 60 per minute per user, `/encode` and `/decode` 10 per minute per user.
- Lockout/backoff after repeated failed logins, same error message for unknown user and bad password.
- Roles enforced in a filter, not inside handlers.

## 11. Docker specification

### Images

- `deploy/docker/api.Dockerfile`: stage 1 `build` (Ubuntu or Debian + GCC, vcpkg with BuildKit cache mounts for the vcpkg binary cache and ccache); stage 2 `runtime` (distroless `cc` or `debian:stable-slim`) copying only the binary and needed shared libs. `USER nonroot`, no shell in the final image if distroless, `HEALTHCHECK` using a tiny built-in `--healthcheck` flag on the binary.
- `detector.Dockerfile`: python slim, pinned requirements, non-root, onnxruntime CPU only.
- `web.Dockerfile`: node build stage, then static files served by Caddy.
- All images: pinned base image tags (by digest in CI), `.dockerignore`, OCI labels, no secrets in layers.

### Compose

- Services: `caddy`, `web`, `api`, `detector`, `postgres`, `redis`, `migrate` (one-shot), optional `prometheus`, `grafana` under the `observability` profile.
- `depends_on` with `condition: service_healthy`; `migrate` runs before `api`.
- Networks `edge` and `backend`; only `caddy` publishes ports.
- Secrets (Docker secrets, files under `deploy/secrets/`, gitignored): `jwt_private_key`, `google_client_secret`, `postgres_password`. App reads `*_FILE` env vars.
- Profiles: `dev` (ports exposed, bind mounts, debug logging) and `prod` (`read_only: true`, `tmpfs: /tmp`, `cap_drop: [ALL]`, `security_opt: [no-new-privileges:true]`, CPU and memory limits, restart policy `unless-stopped`, log rotation).
- Named volumes for Postgres data, Caddy data, and the results store.
- `make` or `just` targets: `up`, `down`, `logs`, `test`, `lint`, `scan`, `loadtest`.

### CI/CD (GitHub Actions)

- **ci.yml** (PRs): build + ctest (gcc, clang), ASan/UBSan job, clang-tidy, web lint and tests, detector tests.
- **integration.yml**: Compose up in CI, run API integration tests and Playwright smoke test.
- **release.yml** (tags / main): build images with Buildx cache, Trivy scan (fail on CRITICAL), push to GHCR tagged with commit SHA and `latest`, generate SBOM.
- **deploy**: SSH or `docker compose pull && up -d` on the VPS via a deploy key stored as a GitHub secret.
- Dependabot for GitHub Actions, npm, pip.

### Deployment

- Single VPS (Hetzner or Oracle free tier), domain with A record, Caddy automatic HTTPS, firewall allowing only 22/80/443, SSH key only.
- Document the exact steps in `docs/DEPLOY.md`.

## 12. AI detector spec

### Data

- Clean images: BOSSbase 1.01 or a public photo set (e.g. a few thousand images), convert to PNG grayscale or RGB, resize or center-crop to 256x256 (record the preprocessing exactly, the service must match it).
- Stego images: produced by **our own C++ CLI** at payload sizes of 5, 10, 25, 50 percent of capacity, with **sequential 1-bit LSB** first. Use cover/stego pairs, and put both members of a pair in the same split (train/val/test = 70/15/15, split by cover image).
- Dataset generator script: `detector/training/make_dataset.py` calling the CLI.

### Model

- Small CNN in PyTorch: fixed high-pass filter bank (e.g. SRM filters or a few 5x5 kernels) as layer 1, then 4-6 conv blocks (conv, BN, ReLU, pooling), global average pool, linear head. Under 2M parameters so CPU inference is fast.
- Training: AdamW, cosine schedule, binary cross-entropy, flip/rot90 augmentation (do not resize or blur, it destroys the signal), early stopping on validation AUC, fixed seeds.
- Evaluate: accuracy, ROC AUC, confusion matrix, per payload size. Save `eval.json` and plots.
- Export to ONNX with dynamic batch size, verify onnxruntime output matches PyTorch within 1e-4 on a sample.

### Service

- `POST /predict` takes image bytes, applies the exact training preprocessing, returns `{stego_probability, verdict, model_version, threshold}`. Verdict threshold chosen at the validation EER point and stored in the model metadata.
- Image decoding limits (max pixels) to prevent decompression bombs.

### Adversarial evaluation (Phase 7)

- Retrain or fine-tune the detector on each placement mode, and also test a detector trained only on sequential LSB against randomized and adaptive stego (domain shift). Report both.
- Output a results table: rows = embedding mode, columns = payload percent, values = detector AUC. Be honest about weaknesses and about limits (a small CNN is not state-of-the-art steganalysis).

## 13. Frontend spec

- Pages: Login/Signup (with "Continue with Google"), Workspace (Encode / Decode / Analyze tabs), History, Admin (users table), 404.
- Auth state: access token in memory, silent refresh on 401 via the refresh cookie with the CSRF header, automatic logout on refresh failure.
- Encode tab: drag-drop cover image, file picker for the secret, password field, placement and bits-per-channel options, **live capacity bar** (calls `/capacity`), progress state, download button.
- Compare view: original vs stego slider, **diff heatmap** toggle, PSNR/SSIM readout.
- Decode tab: drop stego image, password, download recovered file. Friendly message for wrong password or not-a-stego-image.
- Analyze tab: detector probability gauge and verdict, with a note about what the score means.
- UX: loading and error states everywhere, accessible labels, responsive layout, dark mode optional.
- Tests: Vitest for components, Playwright smoke test (register, encode, decode, analyze).

## 14. Database schema (initial migration)

```sql
CREATE EXTENSION IF NOT EXISTS pgcrypto;

CREATE TABLE users (
  id            uuid PRIMARY KEY DEFAULT gen_random_uuid(),
  email         citext UNIQUE NOT NULL,
  password_hash text,                -- null for Google-only accounts
  google_sub    text UNIQUE,
  display_name  text,
  role          text NOT NULL DEFAULT 'user' CHECK (role IN ('user','admin')),
  disabled      boolean NOT NULL DEFAULT false,
  created_at    timestamptz NOT NULL DEFAULT now()
);

CREATE TABLE refresh_tokens (
  id          uuid PRIMARY KEY DEFAULT gen_random_uuid(),
  user_id     uuid NOT NULL REFERENCES users(id) ON DELETE CASCADE,
  family_id   uuid NOT NULL,
  token_hash  bytea UNIQUE NOT NULL,
  expires_at  timestamptz NOT NULL,
  used_at     timestamptz,
  revoked_at  timestamptz,
  created_at  timestamptz NOT NULL DEFAULT now()
);
CREATE INDEX ON refresh_tokens (family_id);

CREATE TABLE jobs (
  id          uuid PRIMARY KEY DEFAULT gen_random_uuid(),
  user_id     uuid NOT NULL REFERENCES users(id) ON DELETE CASCADE,
  type        text NOT NULL CHECK (type IN ('encode','decode','analyze')),
  status      text NOT NULL CHECK (status IN ('queued','running','done','failed')),
  params      jsonb NOT NULL DEFAULT '{}',
  result_path text,
  error_code  text,
  created_at  timestamptz NOT NULL DEFAULT now(),
  finished_at timestamptz
);
CREATE INDEX ON jobs (user_id, created_at DESC);

CREATE TABLE audit_log (
  id         bigserial PRIMARY KEY,
  user_id    uuid,
  action     text NOT NULL,
  ip         inet,
  metadata   jsonb NOT NULL DEFAULT '{}',   -- never secrets or payloads
  created_at timestamptz NOT NULL DEFAULT now()
);
```

(Enable the `citext` extension too.) Migrations are numbered `.sql` files applied by the `migrate` service in order, tracked in a `schema_migrations` table.

## 15. Security requirements

- Threat model in `docs/THREAT_MODEL.md`: token theft, refresh reuse, CSRF, XSS, malicious uploads (decompression bombs, malformed headers), brute force, SSRF via Google fetches (fixed hosts only), secrets leakage, DoS via huge images.
- Strict input limits, timeouts, and memory caps on every upload path. Parser fuzzing.
- Security headers via Caddy: HSTS, `X-Content-Type-Options`, `Referrer-Policy`, a CSP that allows only own origin plus Google sign-in.
- CORS: same-origin in prod, an explicit allowlist in dev.
- Never log request bodies, passwords, tokens, or decrypted content. Redact `Authorization` and cookies.
- Constant-time comparisons for tokens and hashes.
- Dependency pinning and automated scanning (Trivy, Dependabot).
- Document honestly what steganography does **not** provide (it is not a substitute for encryption, and LSB can be detected), in the README.

## 16. Definition of done (final checklist)

- [ ] `docker compose --profile prod up` works from a clean clone with documented secrets setup
- [ ] Live HTTPS demo URL, Google login works end to end
- [ ] CI green: build, tests, sanitizers, clang-tidy, Trivy, image push
- [ ] Property test: 1M round trips, 0 mismatches (result recorded)
- [ ] Fuzzing ran with no open crashes
- [ ] All auth scenarios in `docs/AUTH.md` covered by automated tests
- [ ] Image sizes table (build image vs runtime image) in README
- [ ] Detector results table + chart for all embedding modes
- [ ] Load test report (k6): req/s and p99 for `/capacity`, `/encode`
- [ ] Benchmarks: core MB/s, native
- [ ] README: demo GIF, one-line pitch, architecture diagram, auth sequence diagram, quickstart, design decisions, benchmarks, limitations, future work
- [ ] `docs/DECISIONS.md` lists every fallback or deviation taken

## 17. Demo script (2 minutes)

1. Sign in with Google.
2. Upload a photo and a text file, enter a password, show the capacity bar, encode.
3. Flip between original and stego, then enable the diff heatmap and show PSNR.
4. Decode with the right password, then a wrong one.
5. Run Analyze on a sequential-LSB image (detected) and an adaptive one (less detected), referencing the results chart.
6. Show `docker compose ps` healthy services and the image size table.

## 18. Risks and fallbacks

| Risk | Fallback |
| --- | --- |
| Drogon build time or vcpkg friction | Use Conan or system packages in the Docker build stage, or switch to Crow |
| Google OAuth setup blocked | Ship local auth first; keep Google behind a feature flag with a mocked provider for tests |
| Detector accuracy is weak | Report honestly, increase payload sizes in the evaluation, use the high-pass front end, train longer; the adversarial comparison is still valid |
| ONNX Runtime in C++ is too heavy | Keep the FastAPI detector container (already the default) |
| Time pressure | Cut in this order: Grafana, admin page, PNG support (keep BMP), async job queue. Never cut JWT, Docker, CI, or the detector |
