# ADR-0018. The Wayland server and libwayland are bundled with Chromium; two Ozone backends live side by side

**Status:** Accepted, 2026-12-11

## Context
On Ozone-Wayland, `chrome` talks to x512's Wayland server that runs inside the browser process.
The system HaikuPorts `wayland-server` package does not contain the fixes the browser needs, and
changing a system package would affect all applications.

## Decision
- Build a private copy of the server from `github.com/X547/wayland-server` (pin in
  `wayland-server/UPSTREAM-PIN`) plus `patches/wayland-server/*.patch`, and of libwayland from
  `github.com/X547/wayland` (pin in `wayland-server/LIBWAYLAND-PIN`) plus `patches/wayland-x547/`.
- Give the libraries private names (`libchromium_wayland_server_inproc.so`,
  `libchromium_wayland_{client,cursor,egl,server}.so.N`) so they never collide with system packages.
- Ship them in `lib/` next to `chrome`; `chrome` finds them through `RUNPATH=$ORIGIN/lib`. There is
  no fallback to system copies: if `lib/` is missing, the installation is incomplete.
- Ship the license texts of the server and libwayland with the package.
- Keep two Ozone backends in one `chrome`: native Haiku (`--ozone-platform=haiku`, the default) and
  Wayland (`--ozone-platform=wayland`). Neither is removed.

## Alternatives rejected
- `LIBRARY_PATH` or a launcher script: inherited by child processes and affects all library lookups.
- Installing the server into `/boot/system/non-packaged/lib`: global and shadows the system package.
- Linking the server into `chrome`: libwayland-client loads the server with `dlopen` by name.
- Waiting for HaikuPorts updates: the port needs its own fix cycle.
