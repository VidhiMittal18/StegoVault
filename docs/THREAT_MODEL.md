# Threat model (planned)

The approved specification identifies malicious image uploads, parser errors,
password guessing, token theft/reuse, CSRF, XSS, dependency compromise, secrets
leakage, and resource exhaustion as threats.

The Phase 0 repository has no upload parser, authentication system, API, or
deployment stack. This document is a scope reminder, not evidence that those
threats have been mitigated. Revisit and expand it before exposing any service.
