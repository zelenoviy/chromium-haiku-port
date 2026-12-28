# Status

Chromium 159.0.8154.115 ported to Haiku OS x86_64. Last updated 2026-12-28.

## What works

**Build**
- Cross-compilation from Linux with Chromium's clang, a sysroot copied from Haiku, and Chromium's
  in-tree libc++, libc++abi and libunwind with the HaikuPorts libc++ port.
- Haiku is a separate platform in GN and C++ (`is_haiku`, `OS_HAIKU`, `BUILDFLAG(IS_HAIKU)`);
  `is_linux` is false.
- Rust is enabled with Chromium's rustc and the `x86_64-unknown-haiku` target.
- V8 runs with JIT, the wasm trap handler and the V8 context snapshot.

**Browser**
- Full `chrome` with two Ozone backends in one binary: the native Haiku backend
  (`--ozone-platform=haiku`, default) and the bundled Wayland backend (`--ozone-platform=wayland`).
- Native windows with the Haiku window frame, minimize/maximize/fullscreen, window position,
  optional tabs-in-titlebar (Chrome's own frame), popups, menus and tooltips.
- Keyboard and mouse input, including side buttons and horizontal wheel, cursors, key repeat from
  the Haiku settings, modifier keys following the Haiku keymap, and native input methods (IME).
- Clipboard and drag and drop of text and files, including between Tracker and `chrome`; tab
  dragging, detaching and reattaching.
- Native file dialogs (`BFilePanel`) with file type selection, modal to the parent window.
- Native notifications (`BNotification`) with click handling through `chromium-notification-click`.
- Downloads, printing through `BPrintJob`, the PDF viewer and `--print-to-pdf`.
- Audio output and input through the Media Kit, audio device change notifications, and screen
  capture.
- System light/dark mode and accent colour from the Haiku system colours, updated live.
- Fonts through the system fontconfig, Haiku font settings, `fonts.conf` shipped with the port.
- Password and cookie encryption key stored in the Haiku keystore.
- Crash dumps written by an in-process Crashpad handler.
- Picture-in-picture windows.

**Performance and graphics**
- PartitionAlloc, the allocator shim and BackupRefPtr are enabled.
- WebGL through SwiftShader (Vulkan backend of ANGLE); GL frames are read back into shared memory.
  Enabled by default via `--use-angle=swiftshader-webgl` (explicit `--disable-gpu` disables WebGL).
- Slow startup caused by kernel mutex hand-off was fixed by a Haiku kernel change
  (`patches/haiku/0011`, from RenkuOS).

**Security and packaging**
- Dynamic sandbox on RenkuOS: child processes run in a team jail with a system call filter when
  libroot provides `enter_team_jail` and `restrict_syscalls`.
- Test package `.hpkg` with both backends, the bundled Wayland libraries, their licences and
  Deskbar launchers "Chromium (Native)" and "Chromium (Wayland)".

## What remains

**Port**
- Check startup time on the kernel with the mutex fix.
- Run a 4-hour soak test and check whether the number of memory areas keeps growing.
- Test audio output and microphone input on real hardware and tune latency.
- Check font access of the renderer inside the RenkuOS jail.
- Final package: RPATH so that `chrome` starts without `LIBRARY_PATH`, default browser and URL
  handler registration, official Chromium icon and the name "Chromium", dependencies on CJK and
  emoji fonts, BFS attributes in the package, notification clicks after a browser restart, web app
  shortcuts.
- Smaller items: explicit drag-exit event for tab dragging instead of the current workaround,
  global shortcuts for extensions, whole-tree GN load without `--root-target`, crash dumps with
  stack memory, manual check of the print dialogs, camera capture on real hardware.
- Later: native build of Chromium on Haiku itself and a HaikuPorts recipe.

**Haiku OS (upstream)**
- [`patches/haiku/`](../patches/haiku/) holds 11 patches against Haiku hrev60724, prepared for
  upstream but not yet submitted:

  | Patch | Summary |
  |---|---|
  | 0001 | `wait_for_thread()` fails for a thread that is exiting |
  | 0002, 0003 | synchronize the TSCs of all CPUs (IA32_TSC_ADJUST), do not reset TSCs already in sync |
  | 0004, 0005 | keep MXCSR and the x87 control word on syscall exit and in syscall signal frames |
  | 0006 | unnamed semaphore waiters are not woken after another waiter's timeout |
  | 0007–0009 | `mmap(MAP_FIXED)`, `mprotect` and `munmap` inside large reservations scale with the reservation size; sparse page protections |
  | 0010 | aligned allocation in the runtime_loader heap can fail although there is room |
  | 0011 | kernel mutexes spin while the holder runs (from RenkuOS) |

- Other Haiku issues found during the port, not yet reported: at most 32 file descriptors per
  `SCM_RIGHTS` message, `MSG_CTRUNC` without ancillary data, `pthread_join()` returning `ESRCH`,
  `timegm()` off by one second before 1970, `MCAST_JOIN_GROUP` failing with `EINVAL`, and missing
  dual-stack and multicast features in the network stack.
- Keystore: the keystore is not encrypted on disk, the first launch shows two access prompts, and
  the access window can end up behind the browser window.
- Sandboxing for upstream Haiku needs kernel support similar to the RenkuOS jail.

## Out of scope or dropped

- Widevine and other library CDMs: no CDM exists for Haiku.
- Firefox password import: bookmarks and history import already work; password import is not planned.
- Built-in updater: updates are handled by `pkgman`.
- Enterprise features: device signals, enterprise watermark and device-trust keys.
- Hardware manufacturer and model, drive information, USB image writer and removable media monitor.
- Hardware GPU acceleration, native pixmaps, libdrm, dmabuf/GBM: Haiku has no GPU buffer sharing;
  rendering stays on the CPU, with SwiftShader for WebGL.
- WebXR/VR.
- R5 and other Haiku forks as targets, and architectures other than x86_64.
- Deliberate stubs: horizontal wheel and touch without real hardware, notification action buttons
  and close feedback (not provided by Haiku's notification server), accessibility (Haiku has no
  screen reader API), Wayland `text_input_v3` (the native backend has IME).
