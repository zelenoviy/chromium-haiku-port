# Chromium for Haiku OS

This repository contains the native port of **Chromium 159** to **Haiku OS x86_64**.
Chromium is cross-compiled on a Linux x86_64 host with Chromium's own clang toolchain, and the
result runs on Haiku as a normal application or as an `.hpkg` package.

The port is based on Chromium **159.0.8154.115** (commit `e5982cbe73ad11a203eb68b4c9ca5147251f7056`,
tag `haiku-base-159`). The Chromium changes are kept as patch series in [`patches/`](patches/).

## Install

Prebuilt x86_64 packages for Haiku and RenkuOS are published through a Haiku package repository on
GitHub Pages and as `.hpkg` downloads in [Releases](https://github.com/zelenoviy/chromium-haiku-port/releases).

Add the repository once and install Chromium with `pkgman` (or through HaikuDepot):

```sh
pkgman add-repo https://zelenoviy.github.io/chromium-haiku-port
pkgman refresh
pkgman install chromium
```

Future releases arrive through normal system updates (`pkgman update`). Optional font coverage for
extra scripts: `pkgman install noto_regional`.

## Architecture

- **Native Ozone backend** (`--ozone-platform=haiku`, the default). Windows, input, cursors,
  clipboard, drag and drop, input methods and screen information are implemented on top of the
  Haiku Be API.
- **Out-of-tree Be API shim** ([`native-shim/`](native-shim/)). Code built as part of Chromium uses
  Chromium's own libc++ without RTTI, while `libbe` uses Haiku's libstdc++ and RTTI, and the two
  cannot be mixed safely in one binary. The shim is therefore built separately against `libbe` as
  `libchromium_haiku_native.so`, which Chromium loads at run time through a small C interface
  (`ui/haiku_native/haiku_native_api.h` in the Chromium tree). It also builds the notification click
  helper `chromium-notification-click`.
- **Optional bundled Wayland backend** (`--ozone-platform=wayland`). The Ozone-Wayland backend talks
  to x512's in-process Wayland server for Haiku. The server and libwayland are built from the pinned
  x512 sources with private library names (`libchromium_wayland_*.so`) and shipped in the package,
  so they never clash with the system Wayland packages. See [`wayland-server/`](wayland-server/).
- **RenkuOS sandbox**. On RenkuOS, whose libroot provides `enter_team_jail` and `restrict_syscalls`,
  Chromium starts its child processes in a team jail with a system call filter. On upstream Haiku,
  which has no such kernel support, Chromium runs without a sandbox.
- **Software rendering and WebGL**. Window compositing and 2D canvas use Skia on the CPU. WebGL uses
  the SwiftShader library bundled with Chromium, through ANGLE.

## Status

The browser works: windows, tabs, input, clipboard, drag and drop, file dialogs, downloads, native
notifications, printing, PDF viewing, audio output and input, screen capture, system light/dark
theme, developer tools and extensions. PartitionAlloc is enabled.

WebGL through SwiftShader is enabled by default. Font access inside the RenkuOS sandbox was verified
working on 2026-12-28.

Still to check: a 4-hour soak test, audio output and microphone input on real hardware, and manual
checks of the print dialogs and camera capture. Open questions: hardware GPU acceleration, and global
keyboard shortcuts and media keys. Details, remaining work and intentionally dropped features are
listed in [docs/STATUS.md](docs/STATUS.md).

## Repository layout

| Path | Contents |
|---|---|
| `scripts/` | Numbered scripts that reproduce the whole build from scratch |
| `patches/chromium/` | Patch series for the Chromium source tree (145 patches) |
| `patches/{v8,angle,dawn,...}/` | Patch series for Chromium sub-repositories |
| `patches/wayland-server/`, `patches/wayland-x547/` | Patches for the bundled x512 Wayland server and libwayland |
| `patches/haiku/` | Optional Haiku kernel and runtime_loader patches found while porting |
| `native-shim/` | Be API shim sources and `build-shim.sh` |
| `wayland-server/` | Build script, source pins and licences of the bundled Wayland stack |
| `gn-work/` | GN generation (`gen-chrome.sh`, `gen-haiku.sh`), patch export/apply, build helpers |
| `tools/` | Sysroot creation (`make-sysroot.sh`, `sysroot-packages.txt`), `hclang`/`hclang++`, pkg-config wrapper |
| `packaging/` | `.hpkg` creation (`make-hpkg.sh`), launchers, fontconfig configuration |
| `docs/` | Status, architecture decisions (`docs/adr/`) and credits |
| `paths.sh` | Paths shared by all scripts, overridable through environment variables |

## Prerequisites

- Linux x86_64 host with `git`, `python3`, `curl`, `tar`, `xz`, `pkg-config`, OpenSSH (`ssh`, `scp`),
  `binutils` (`readelf`), the development files of `libexpat` and a C compiler for the
  host tools of the Wayland build (`gcc`). Chromium's clang is downloaded by `gclient runhooks`.
- About 100 GB of free disk space and, for linking `chrome`, at least 16 GB of RAM.
- A Haiku x86_64 system (real machine or VM) reachable over SSH, used to copy the sysroot and,
  optionally, to deploy a build.
- For the package: the Haiku host tools `package`, `rc`, `xres`, `resattr` and `addattr` and the licence texts
  from a Haiku source tree (see step 7).

Environment variables (all optional, see [`paths.sh`](paths.sh)):

| Variable | Default |
|---|---|
| `WORKSPACE` | the directory that contains this repository |
| `CHROMIUM158` | `$WORKSPACE/chromium158`; the directory that contains the Chromium checkout |
| `CHROMIUM_SRC` | `$CHROMIUM158/src` |
| `DEPOT_TOOLS` | `$WORKSPACE/depot_tools` |
| `SYSROOT_BASE` | `$WORKSPACE/sysroot` |
| `HAIKU_SYSROOT` | `$SYSROOT_BASE/current` |
| `HAIKU_REFS` | `$WORKSPACE/refs` |
| `WAYLAND_BUILD` | `$WORKSPACE/wayland-server-build` |
| `HAIKU_SSH_HOST` | `haiku`; see below |
| `HAIKU_SOURCE` | unset; a Haiku source tree |
| `HAIKU_TOOLS` | `$HAIKU_SOURCE/generated*/objects/linux/x86_64/release/tools` |
| `HAIKU_LICENSES` | `$HAIKU_SOURCE/data/system/data/licenses` |
| `HAIKU_PRIVATE_HEADERS` | `$HAIKU_SOURCE/headers/private`, then the private headers in the sysroot |

To keep machine-specific settings without exporting them in every shell, create `paths.local.sh` in
the root of this repository. Git ignores this file, and `paths.sh` reads it before setting the
defaults. Assign defaults there so that the environment still takes precedence:

```sh
: "${HAIKU_SOURCE:=/path/to/haiku}"
: "${HAIKU_SSH_HOST:=user@192.0.2.10}"
```

### Connecting to Haiku

All scripts that connect to Haiku use `HAIKU_SSH_HOST`: `scripts/03-build-sysroot.sh`,
`tools/make-sysroot.sh`, `tools/guest-install-pinned.sh`, `gn-work/deploy-chrome.sh`,
`gn-work/cdp/js.sh` and the `--deploy` options of `native-shim/build-shim.sh` and
`wayland-server/build-wayland-server.sh`. Set it to `user@host` or to a `Host` entry in
`~/.ssh/config`. Key-based login must work. If the variable is unset, the scripts use the SSH host
named `haiku`, which you can define like this (the older name `GUEST` is accepted when
`HAIKU_SSH_HOST` is unset):

```text
Host haiku
    HostName 192.0.2.10
    User user
```

## Building

Clone this repository next to where the Chromium checkout should go, for example as
`$WORKSPACE/haiku-port`, then run the numbered scripts in order:

```sh
# 1. depot_tools and Chromium 159.0.8154.115 at the pinned commit
scripts/01-fetch-chromium.sh

# 2. apply the patch series (use --check to only verify)
scripts/02-apply-patches.sh

# 3. copy the Haiku sysroot from a Haiku system over SSH
HAIKU_SSH_HOST=my-haiku scripts/03-build-sysroot.sh

# 4. native shim, and the bundled Wayland libraries
scripts/04-build-native-shim.sh --with-wayland

# 5. gn gen and build chrome
scripts/05-build-chrome.sh --offline

# 6. portable folder (optional, no package)
scripts/06-stage-portable.sh

# 7. Haiku package
HAIKU_SOURCE=/path/to/haiku scripts/07-package-hpkg.sh
```

1. **Fetch.** Clones `depot_tools` if needed, fetches Chromium with `fetch --nohooks chromium`,
   checks out the pinned base commit and runs `gclient sync` and `gclient runhooks`.
2. **Patch.** `gn-work/apply-patches.sh` checks that every repository is at the revision recorded in
   the base commit, then applies `patches/chromium/*.patch` and the 14 sub-repository series with
   `git am --3way`. The reverse direction, exporting the series, is `gn-work/export-patches.sh`.
   It exports the branch `haiku-port-159` of Chromium and of each sub-repository, or the current
   HEAD of a repository that has no such branch.
3. **Sysroot.** `tools/make-sysroot.sh` copies headers and libraries from the Haiku system and adds
   the pinned HaikuPorts packages. `scripts/03-build-sysroot.sh --install-packages` installs the
   pinned runtime packages on that system first. `REPO=<url>` selects another package mirror.
4. **Shim and Wayland.** Builds `libchromium_haiku_native.so` and `chromium-notification-click`.
   With `--with-wayland`, the pinned `X547/wayland` and `X547/wayland-server` repositories are cloned
   into `$HAIKU_REFS` and built with the patches from `patches/wayland-*`.
5. **Chrome.** `gn-work/gen-chrome.sh` writes `out/haiku-chrome/args.gn` and runs `gn gen`; then
   `autoninja` builds `chrome`. `--jobs N` limits parallelism.
6. **Portable folder.** To run the build without installing it, `scripts/06-stage-portable.sh`
   assembles `out/portable/chromium/` with the same files as the package, without creating an `.hpkg`:
   `Chromium` (the Ninja `chrome` binary, renamed), the `.pak` files, `icudtl.dat`, snapshots,
   `locales/`, SwiftShader, `fonts.conf`, `chromium-notification-click`, `lib/` with the native shim
   and the bundled Wayland libraries, and `chromium-webapp-launch`. `--out DIR` or `PORTABLE_OUT`
   choose another directory. Copy the folder to Haiku and start `./Chromium`. Native Ozone is the
   default; pass `--ozone-platform=wayland` for the bundled Wayland backend. It needs the Haiku host
   tools `rc`, `xres` and `resattr` (see step 7) to attach the application resources and BFS
   attributes.
7. **Package.** `packaging/make-hpkg.sh` collects `Chromium`, resources, the shim and the Wayland
   libraries into `out/packaging/chromium-*.hpkg`. It needs the host tools
   `package`, `rc`, `xres` and `resattr` built from Haiku sources. To build them, clone Haiku and
   its buildtools, then:

   ```sh
   git clone https://review.haiku-os.org/haiku
   git clone https://review.haiku-os.org/buildtools
   cd buildtools/jam && make && cd ../..
   mkdir haiku/generated.x86_64 && cd haiku/generated.x86_64
   ../configure --cross-tools-source ../../buildtools --build-cross-tools x86_64
   ../../buildtools/jam/jam -q package rc xres resattr addattr
   ```

   Then set `HAIKU_SOURCE` to the `haiku/` directory, or set `HAIKU_TOOLS` to
   `haiku/generated.x86_64/objects/linux/x86_64/release/tools` and `HAIKU_LICENSES` to
   `haiku/data/system/data/licenses`.


### Updating a build on Haiku

`gn-work/deploy-chrome.sh` updates an existing Chromium installation in `/boot/home/chr` on Haiku
over SSH: it replaces `chrome`, the native shim and the notification helper. For the first
installation, copy the portable folder there and rename `Chromium` to `chrome`. The Haiku system
needs `rc`, `xres`, `mimeset` and `catattr` for this. `wayland-server/build-wayland-server.sh --deploy`
updates the bundled Wayland libraries. To run JavaScript in Chromium started with
`--remote-debugging-port=9223`, use `gn-work/cdp/js.sh TARGET JS`.

### Optional Haiku kernel patches

[`patches/haiku/`](patches/haiku/) contains fixes for Haiku kernel and runtime_loader bugs that were
found while porting Chromium (thread exit and `wait_for_thread`, TSC synchronization between CPUs,
MXCSR and x87 control word across system calls, semaphore wakeups, virtual memory operations inside
large reservations, aligned allocation, kernel mutex spinning). Chromium runs without them, but
some tests and the startup performance depend on them. Apply them to a Haiku source tree with
`git am patches/haiku/*.patch` and build Haiku as usual.

## Documentation

- [docs/STATUS.md](docs/STATUS.md): what works, what remains, what is out of scope
- [docs/adr/](docs/adr/): architecture decisions
- [docs/CREDITS.md](docs/CREDITS.md): projects and authors whose work this port builds on

## Credits and license

The port builds on earlier Haiku ports and on the work of the Haiku, HaikuPorts and x512 projects;
see [docs/CREDITS.md](docs/CREDITS.md). Chromium and this port are licensed under the BSD 3-clause
license (see `LICENSE` in the Chromium tree). The bundled Wayland components keep their own
licenses, see [`wayland-server/licenses/`](wayland-server/licenses/).
