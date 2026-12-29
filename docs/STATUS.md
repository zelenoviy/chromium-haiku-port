# Status

Chromium 159.0.8154.115 ported to Haiku OS x86_64. Last updated 2026-12-30.

## Release

The first release, [v159.0.8154.115-1](https://github.com/zelenoviy/chromium-haiku-port/releases/tag/v159.0.8154.115-1),
is published as the package `chromium-159.0.8154.115-1-x86_64.hpkg` (about 146 MB). It is also
available through the Haiku package repository at <https://zelenoviy.github.io/chromium-haiku-port>:

```sh
pkgman add-repo https://zelenoviy.github.io/chromium-haiku-port
pkgman refresh
pkgman install chromium
```

The package is larger than the 100 MB limit for files stored in git, so it is attached to the GitHub
release. When a release is published, a GitHub Actions workflow downloads the release assets
(`repo`, `repo.sha256`, `repo.info` and the packages) and deploys them to GitHub Pages, with the
packages in `packages/`. A new release therefore updates the package repository automatically.

**Release build.** The release is built in a separate output directory with the same GN arguments as
the development build, plus `dcheck_always_on = false` and `symbol_level = 1`. The development
build is a non-official release build, so Chromium enables its DCHECK checks there by default; a
failed DCHECK is useful during development but must not stop the browser for users. `symbol_level = 1`
keeps function names and line numbers in the unstripped binary, which is kept aside to analyse crash
reports, while the binaries in the package are stripped.

## What works

**Build**
- Cross-compilation from Linux with Chromium's clang, a sysroot copied from Haiku, and Chromium's
  in-tree libc++, libc++abi and libunwind with the HaikuPorts libc++ port.
- Haiku is a separate platform in GN and C++ (`is_haiku`, `OS_HAIKU`, `BUILDFLAG(IS_HAIKU)`);
  `is_linux` is false.
- Rust is enabled with Chromium's rustc and the `x86_64-unknown-haiku` target.
- V8 runs with JIT, the wasm trap handler and the V8 context snapshot.

**Browser**
- Full Chromium browser with two Ozone backends in one binary: the native Haiku backend
  (`--ozone-platform=haiku`, default) and the bundled Wayland backend (`--ozone-platform=wayland`).
  The installed executable is `Chromium`. Tracker, `open` and a second launch deliver files and
  URLs to that application through `B_REFS_RECEIVED` and `B_ARGV_RECEIVED`.
- Native windows with the Haiku window frame, minimize/maximize/fullscreen, window position,
  optional tabs-in-titlebar (Chrome's own frame), popups, menus and tooltips.
- Keyboard and mouse input, including side buttons and horizontal wheel, cursors, key repeat from
  the Haiku settings, modifier keys following the Haiku keymap, and native input methods (IME).
- Clipboard and drag and drop of text and files, including between Tracker and Chromium; tab
  dragging, detaching and reattaching.
- Native file dialogs (`BFilePanel`) with file type selection, modal to the parent window.
- Native notifications (`BNotification`) with click handling through `chromium-notification-click`.
- Downloads, printing through `BPrintJob`, the PDF viewer and `--print-to-pdf`.
- Audio output and input through the Media Kit, audio device change notifications, and screen
  capture.
- System light/dark mode and accent colour from the Haiku system colours, updated live.
- Fonts through the system fontconfig, Haiku font settings, `fonts.conf` shipped with the port.
- Password and cookie encryption key stored in the Haiku keystore.
- Crash dumps containing the call stack, written by an in-process Crashpad handler (see the
  limitations under "What remains").
- Picture-in-picture windows.

**Performance and graphics**
- PartitionAlloc, the allocator shim and BackupRefPtr are enabled.
- WebGL through SwiftShader (Vulkan backend of ANGLE); GL frames are read back into shared memory.
  Enabled by default via `--use-angle=swiftshader-webgl` (explicit `--disable-gpu` disables WebGL).
- Slow startup caused by kernel mutex hand-off was fixed by a Haiku kernel change
  (`patches/haiku/0011`, from RenkuOS).

**Security and packaging**
- Dynamic sandbox on RenkuOS: child processes run in a team jail with a system call filter when
  libroot provides `enter_team_jail` and `restrict_syscalls`. Font access of the renderer inside
  the RenkuOS jail was verified on 2026-12-28: Latin, Cyrillic and Japanese text render without
  errors (emoji need a font that contains them, as outside the jail).
- Release package `chromium-*.hpkg` with both backends, the bundled Wayland libraries, their licences
  and one Deskbar launcher, `Chromium`. The package installs and updates through `pkgman` and
  HaikuDepot from the package repository above.

## What remains

**Checks**
- Run a 4-hour soak test and check whether the number of memory areas keeps growing.
- Test audio output and microphone input on real hardware and tune latency.
- Check the print dialogs and camera capture manually.

**Smaller port items**
- Crash dumps: the in-process Crashpad dumps contain the call stack but neither the stack memory
  contents nor module build IDs, so symbolization needs the matching unstripped binary. Planned: add
  the crashing thread's stack memory and build IDs, and later write an out-of-process handler using
  the Haiku debugger API.
- Whole-tree GN load without `--root-target`.
- Later: native build of Chromium on Haiku itself.

**Open question: GPU acceleration**
3D (WebGL) is rendered on the CPU by SwiftShader; there is no hardware acceleration. This depends on
GPU drivers in Haiku and its forks and stays open until that is settled. Chromium's 3D layers, ANGLE
(WebGL) and Dawn (WebGPU), work best on top of Vulkan, and ANGLE can also use OpenGL ES. Besides the
driver, a Vulkan driver needs a window surface extension, and the forks currently use different ones
(`VK_RFIVE_view_surface` in R5, `VK_RENKU_surface` in RenkuOS). Options:
- wait for a common Vulkan window surface extension and write one backend for all systems;
- add presentation for each existing surface extension separately;
- use OpenGL ES through Mesa where it already runs on hardware, and run ANGLE on top of it (WebGPU
  would not be covered).

**Open question: global keyboard shortcuts and media keys**
System-wide keyboard shortcuts and media keys (play/pause, next, and volume keys controlling Chromium
media) are not implemented. This stays open until Haiku or its forks provide an API for system-wide
shortcuts. Currently Haiku and its forks have no such API for applications; air/OS has only its own
`media_controls_server`. Extension shortcuts currently work only while a Chromium window is active.

**Haiku OS patches and issues**

[`patches/haiku/`](../patches/haiku/) holds 11 patches against Haiku, found while porting Chromium.
Their status in RenkuOS:

| Patch | Summary | RenkuOS status |
|---|---|---|
| 0001 | `wait_for_thread()` fails for a thread that is exiting (`pthread_join()` returns `ESRCH`) | fixed by RenkuOS independently ([#1589](https://github.com/RenkuOS/Source/pull/1589)) |
| 0002, 0003 | synchronize the TSCs of all CPUs (IA32_TSC_ADJUST), do not reset TSCs already in sync | merged, [#2144](https://github.com/RenkuOS/Source/pull/2144) |
| 0004, 0005 | keep MXCSR and the x87 control word on syscall exit and in syscall signal frames | merged, [#2142](https://github.com/RenkuOS/Source/pull/2142) |
| 0006 | unnamed semaphore waiters are not woken after another waiter's timeout | not affected: the upstream regression that causes it (df4b5b5804) is not in RenkuOS |
| 0007 | `mmap(MAP_FIXED)`, `mprotect` and `munmap` inside large reservations scale with the reservation size | open, [#2141](https://github.com/RenkuOS/Source/pull/2141) |
| 0008, 0009 | sparse page protections; committed pages counted from the chunks | merged, [#2140](https://github.com/RenkuOS/Source/pull/2140) |
| 0010 | aligned allocation in the runtime_loader heap can fail although there is room | merged, [#2143](https://github.com/RenkuOS/Source/pull/2143) |
| 0011 | kernel mutexes spin while the holder runs | RenkuOS's own change, ported from air/OS; still open there as [#2055](https://github.com/RenkuOS/Source/pull/2055) |

Other changes in RenkuOS:
- app_server crash caused by a stale focus pointer when a window is removed: merged,
  [#2380](https://github.com/RenkuOS/Source/pull/2380).
- Clear the x87/MMX registers on context switch and `exec()`: open,
  [#2418](https://github.com/RenkuOS/Source/pull/2418).
- TSC monotonicity test on 32-bit SMP and without an invariant TSC: open,
  [#2417](https://github.com/RenkuOS/Source/pull/2417).

Other Haiku issues found during the port:

| Issue | RenkuOS status |
|---|---|
| at most 32 file descriptors per `SCM_RIGHTS` message | not fixed |
| `MSG_CTRUNC` set for a message without ancillary data | fixed by RenkuOS ([#144](https://github.com/RenkuOS/Source/pull/144)) |
| `pthread_join()` returning `ESRCH` | same as patch 0001, fixed by RenkuOS |
| `timegm()` off by one second before 1970 | not fixed |
| `MCAST_JOIN_GROUP` failing with `EINVAL` | fixed by RenkuOS |
| no dual-stack sockets (IPv6 sockets accepting IPv4) | not in main; open as [#2361](https://github.com/RenkuOS/Source/pull/2361) (TCP) and [#2362](https://github.com/RenkuOS/Source/pull/2362) (UDP) |
| missing multicast features (IPv6 multicast loop and interface selection) | implemented by RenkuOS |
| `int3` hangs the team after `disable_debugger(1)` | not fixed |
| `gmtime_r()` wrong for very large or negative times | not fixed; reported as [issue #2300](https://github.com/RenkuOS/Source/issues/2300) |
| `getcwd()` still returns the path after the current directory was removed | not fixed |
| `setrlimit(RLIMIT_AS)` / `RLIMIT_DATA` not supported | not fixed |
| `notification_server` does not break a line at a newline that follows a word directly | not fixed |
| `NAME_MAX` includes the terminating NUL | unchanged (ABI constant) |

- Keystore: the keystore is not encrypted on disk, the first launch shows two access prompts, and
  the access window can end up behind the browser window.
- Sandboxing for upstream Haiku needs kernel support similar to the RenkuOS jail.

## Out of scope or dropped

- Proper drag-exit handling for tab dragging in Wayland: not planned, as there are no plans to submit
  this change to upstream Chromium. The existing drag-exit workaround (patch 0104) is used only by the
  fallback Wayland backend (`--ozone-platform=wayland`) and goes away if that backend is dropped.
  The native Haiku backend handles tab dragging properly.
- Widevine and other library CDMs: no CDM exists for Haiku.
- Firefox password import: bookmarks and history import already work; password import is not planned.
- Built-in updater: updates are handled by `pkgman`.
- Enterprise features: device signals, enterprise watermark and device-trust keys.
- Hardware manufacturer and model, drive information, USB image writer and removable media monitor.
- Hardware GPU acceleration, native pixmaps, libdrm, dmabuf/GBM: Haiku has no GPU buffer sharing;
  rendering stays on the CPU, with SwiftShader for WebGL (see the open question above).
- WebXR/VR.
- R5 and other Haiku forks as targets, and architectures other than x86_64.
- Deliberate stubs: horizontal wheel and touch without real hardware, notification action buttons
  and close feedback (not provided by Haiku's notification server), accessibility (Haiku has no
  screen reader API), Wayland `text_input_v3` (the native backend has IME).
