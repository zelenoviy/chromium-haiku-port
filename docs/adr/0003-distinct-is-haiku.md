# ADR-0003. Separate `is_haiku` / `OS_HAIKU`, with `is_posix=true` and `is_linux=false`

**Status:** Accepted, 2026-12-09

## Context
A platform can be described in GN either as its own OS or by pretending to be Linux or BSD to reuse
their cases.

## Decision
`is_haiku = current_os == "haiku"`; `is_posix` is true and `is_linux` is false. In C++ Haiku defines
`OS_HAIKU` and `BUILDFLAG(IS_HAIKU)`, which are part of `OS_POSIX`. Platform-specific places use
explicit `is_haiku` / `BUILDFLAG(IS_HAIKU)` conditions.

## Consequences
- No hidden Linux assumptions (epoll, `/proc`, glibc); the compiler and GN show where a Haiku branch is needed.
- More edits in GN files and OS lists across the tree, but each edit is clear and does not affect Linux.

## Alternatives
- `is_linux=true`: fewer GN edits, but Linux code is compiled and fails at run time.
- Pretending to be BSD: pulls in BSD specifics (sysctl, kqueue) that Haiku does not have.
