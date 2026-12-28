# ADR-0015. How Haiku identifies itself to web sites

**Status:** Accepted, 2026-12-10

## Context
Chromium reports the platform in the User-Agent string, in `navigator.platform` and in the
User-Agent Client Hints. FreeBSD and OpenBSD report Linux tokens there; reporting "Haiku" is honest
but breaks some sites that check for known platforms.

## Decision
A GN argument `haiku_ua_report_haiku` (`build/config/haiku/haiku.gni`, default `false`) sets the
buildflag `HAIKU_UA_REPORT_HAIKU`, used by both embedder_support and Blink so that all places agree.

| | `false` (default) | `true` |
|---|---|---|
| User-Agent | `X11; Linux x86_64` | `Haiku x86_64` |
| `navigator.platform` | `Linux x86_64` | `Haiku x86_64` |
| `Sec-CH-UA-Platform` | `Linux` | `Haiku` |
| `Sec-CH-UA-Platform-Version` | empty (as on Linux) | Haiku version from `SysInfo` |

A buildflag is used instead of a command-line switch because `navigator.platform` is computed in the
renderer, and a switch would have to be forwarded to every child process.
