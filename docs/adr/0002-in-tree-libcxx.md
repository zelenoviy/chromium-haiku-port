# ADR-0002. Use Chromium's in-tree libc++, libc++abi and libunwind with the HaikuPorts patch

**Status:** Accepted, 2026-12-09

## Context
Chromium builds with its own libc++ (`use_custom_libcxx=true`). Upstream libc++ does not know Haiku;
HaikuPorts maintains a libc++ port for Haiku, and libunwind supports Haiku upstream.

## Decision
Use `third_party/libc++`, `third_party/libc++abi` and `third_party/libunwind` from the Chromium tree.
Apply the HaikuPorts libc++ patch plus a fix for `<ctype.h>` macros, and one change in libc++abi
(`__cxa_thread_atexit`). libunwind is unchanged.

## Consequences
- Same libc++ configuration as the Linux build.
- The patches live in the submodule branches and are exported to `patches/libc++`.
- With a static libc++ in several shared libraries, `std::` exceptions are not caught by type across
  library boundaries, as on Linux.

## Alternatives
- libstdc++ from Haiku's gcc: different ABI, and Chromium hardly supports `use_custom_libcxx=false`.
- System libc++ from HaikuPorts: different version and configuration.
