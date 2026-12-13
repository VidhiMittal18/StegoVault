# Authentication

## Phase 2 implementation

Local registration and login are implemented in `api/src` using Drogon,
PostgreSQL, and libsodium's `crypto_pwhash_str` (Argon2id). Email addresses are
normalized to lowercase and stored in a case-insensitive `citext` column;
whitespace is rejected rather than trimmed. Passwords must contain at least 10
characters, are rejected when present in the small common-password list in
`auth.cpp`, and are never logged or returned.
Login uses the same `invalid_credentials` response for an unknown account and
a wrong password; unknown accounts also incur a dummy password-hash check.

Access tokens are signed using RS256 (RSA, at least 2048 bits) and have a
15-minute lifetime. The verifier accepts only `alg=RS256` with the configured
`kid`, and validates the RSA signature, issuer, audience, expiration, issue
time, subject, and role. Configure `STEGOVAULT_JWT_ISSUER`,
`STEGOVAULT_JWT_AUDIENCE`, `STEGOVAULT_JWT_KEY_ID`,
`STEGOVAULT_JWT_PRIVATE_KEY_FILE`, and `STEGOVAULT_JWT_PUBLIC_KEY_FILE`.
There is currently one configured key; key rotation and a JWKS endpoint are
not implemented.

Each login or registration creates an independent refresh-token family. Refresh
tokens are 256-bit random opaque values, last seven days, and are stored only
as SHA-256 hashes in PostgreSQL. They are delivered in a cookie with
`HttpOnly; Secure; SameSite=Strict; Path=/api/v1/auth`; refresh requests rotate
the token atomically. Reuse of a consumed token revokes every token in its
family. Logout revokes the family associated with the refresh cookie.

Every API response includes an `X-Request-ID`. JSON errors follow
`{ "error": { "code": "...", "message": "...", "request_id": "..." } }`.
The current API does not persist audit events, blacklist access-token `jti`s,
or revoke already-issued access tokens on logout; an access token remains
valid until its expiry. Password/login rate limits and account lockout are also
not implemented.

## Not implemented (later plan phases)

- Google OIDC Authorization Code + PKCE, server-side ID-token verification,
  and one-time code exchange.
- Redis rate limiting, access-token blacklist, and persistent audit logging.
- Central role-based authorization filters, administrative-user routes,
  CSRF protections, security headers, and JWKS/key rotation.

Do not treat this implementation as a completed security review or as suitable
for sensitive production data. See `.azure/project-plan.md` and
`docs/THREAT_MODEL.md` for the broader threat model and remaining controls.
