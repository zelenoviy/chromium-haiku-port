# ADR-0001. Cross-compile from Linux with Chromium's clang

**Status:** Accepted, 2026-12-09

## Context
Chromium builds are large and Chromium supports only clang and its own build tools. Chromium's clang
already has an `x86_64-unknown-haiku` driver and links executables the same way Haiku's gcc does.

## Decision
Build on Linux with the clang from `third_party/llvm-build`, using `--target=x86_64-unknown-haiku`
and `--sysroot` pointing to a copy of a Haiku system. From Haiku's gcc only the startup files and
`libgcc` are used (`-B`/`-L`, `haiku_gcc_lib_dir`), because there is no compiler-rt for Haiku.

## Consequences
- Fast host builds; a Haiku system is needed only to copy the sysroot and to run the result.
- The sysroot must match the target Haiku version (`tools/make-sysroot.sh`).
- The Haiku driver in clang must be rechecked when Chromium updates clang.

## Alternatives
- Native build on Haiku: slow, and Chromium's build tools would themselves need a port.
- Haiku cross-gcc: Chromium does not officially support gcc, and it would use libstdc++ instead of libc++.
