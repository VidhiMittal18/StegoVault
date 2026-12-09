# Authentication design (planned)

Authentication is specified in `.azure/project-plan.md` and is not implemented
in the Phase 0 foundation. Planned controls include short-lived RS256 access
tokens, rotating opaque refresh tokens, reuse detection, Google OIDC with PKCE,
and server-side role/rate-limit enforcement.

Do not configure or use credentials until the API phase implements and tests
these controls.
