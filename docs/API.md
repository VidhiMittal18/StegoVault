# API

The Phase 2 API is a C++20 Drogon application backed by PostgreSQL and
`StegoVault::core`. It listens on port 8080 by default; configure database,
listener, and RS256 key settings using the `STEGOVAULT_*` environment variables
listed in `README.md`. Sorted SQL files in `api/migrations` are applied once at
startup and recorded in `schema_migrations`.

All routes below are under `/api/v1`. JSON errors use
`{ "error": { "code": "STRING", "message": "...", "request_id": "..." } }`.
Each response includes an `X-Request-ID` header; request completion events are
written as JSON lines to stderr.

| Method | Path | Auth | Request and response |
| --- | --- | --- | --- |
| POST | `/auth/register` | none | JSON `{email,password}`; returns a 15-minute RS256 access token and sets the refresh cookie |
| POST | `/auth/login` | none | JSON `{email,password}`; returns the same token/cookie shape |
| POST | `/auth/refresh` | refresh cookie | Rotates the refresh token and returns a new access token |
| POST | `/auth/logout` | access token | Revokes the refresh family associated with the cookie and expires it |
| GET | `/me` | bearer access token | Returns `id`, `email`, and `role` |
| POST | `/encode` | bearer access token | Multipart `cover`, `file`, `password`; optional `placement=seq\|rand\|adaptive`, `bits=1\|2\|4`; returns BMP/PNG |
| POST | `/decode` | bearer access token | Multipart `image`, `password`; returns extracted file bytes |
| POST | `/capacity` | bearer access token | Multipart `image`; returns width/height and capacity bytes for each supported bit depth |
| POST | `/quality` | bearer access token | Multipart `original`, `compared`; returns PSNR, SSIM, and `diff_png_base64` |
| GET | `/health` | none | Liveness response `{ "status": "ok" }` |
| GET | `/ready` | none | Checks PostgreSQL connectivity and returns `503` when unavailable |

Access tokens are sent using `Authorization: Bearer <token>`. Refresh values
are only sent as a `Secure`, `HttpOnly`, `SameSite=Strict` cookie scoped to
`/api/v1/auth`; they are not returned in JSON. Images are limited to 10 MB,
secret files to 5 MB, and BMP/PNG magic bytes are checked before the core
decoder is called. Uploaded files are processed from a per-request temporary
directory, removed by RAII cleanup.

`api/tests/auth_tests.cpp` contains standalone auth unit tests. Run them with
`ctest --test-dir build/dev -R api_auth`. The external-service HTTP journey,
including account registration/login, refresh rotation/reuse, protected
requests, and HTTP encode/decode, is in `api/tests/integration.py`; it requires
a running API and PostgreSQL and is intentionally not registered in CTest.

## Deferred routes and controls

The approved plan also specifies Google OIDC, `/analyze`, jobs,
history, admin routes, and `/metrics`. They are not implemented in Phase 2.
Redis-backed rate limiting, RBAC filters, CSRF defenses, blacklist-backed
logout, detector and async-job processing remain later-phase work.
