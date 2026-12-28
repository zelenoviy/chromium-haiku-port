# Architecture decisions

| ADR | Decision |
|---|---|
| [0001](0001-cross-compile-with-chromium-clang.md) | Cross-compile from Linux with Chromium's clang |
| [0002](0002-in-tree-libcxx.md) | Chromium's in-tree libc++ with the HaikuPorts patch |
| [0003](0003-distinct-is-haiku.md) | Separate `is_haiku`, `is_linux=false` |
| [0005](0005-prior-art-policy.md) | Policy for using existing ports |
| [0007](0007-rust.md) | Rust is enabled for Haiku |
| [0010](0010-io-pump-on-poll.md) | I/O message pump on `poll()` |
| [0012](0012-shared-memory-and-handle-passing.md) | Shared memory in `/var/shared_memory`, 32 descriptors per `SCM_RIGHTS` message |
| [0013](0013-file-path-watcher-node-monitor.md) | FilePathWatcher on the Haiku node monitor |
| [0014](0014-skia-font-manager.md) | System fontconfig and the Linux font path |
| [0015](0015-user-agent-platform.md) | Platform reported to web sites |
| [0018](0018-wayland-server-bundled-in-chrome.md) | Bundled Wayland server and libwayland; two Ozone backends |
