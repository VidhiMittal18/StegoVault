# Architecture

The target system is documented in `.azure/project-plan.md`. It separates the
network-independent C++ core from the CLI, API, database/cache, browser client,
and optional detector service. This foundation currently contains only the
build/test skeleton; service boundaries will be added with their respective
phases.
