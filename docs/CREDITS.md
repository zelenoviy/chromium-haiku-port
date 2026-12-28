# Credits

This port builds on earlier work by other people and projects. Thank you to everyone listed here.
Patches that reuse code or ideas say so in their header (`Based on ...` or `Informed by ...`).

| Who | Project | What the port took |
|---|---|---|
| Gerasim Troeglazov (3dEyes) | QtWebEngine 5.15 for Haiku (HaikuPorts) | Audio backend structure on `BSoundPlayer` (adapted, BSD-style); approach for the V8 wasm trap handler |
| Gerasim Troeglazov (3dEyes) | Firefox for Haiku (HaikuPorts) | Ideas for child process launch, file dialogs and notifications |
| Gerasim Troeglazov (3dEyes) | cubeb Haiku backend, Qt Haiku plugins | Audio architecture and API reference; file dialog and notification behaviour |
| x512 | [wayland-server](https://github.com/X547/wayland-server) for Haiku | The in-process Wayland server bundled with the port (MIT; `server-decoration.xml` LGPL-2.1) |
| x512 | [libwayland fork](https://github.com/X547/wayland), branch `inproc-haiku` | The libwayland libraries bundled with the port (MIT) |
| rainygirl | R Chromium / RenkuOS rchromium (Chromium 154) | V8 platform file (adapted, BSD-style); approaches for platform stubs; list of problem areas |
| idumych | rchromium-renku | Reference for fonts and packaging ideas |
| Jonatã Bolzan Loss (Subtitld) | qtwebengine-haiku (Qt 6.10 / Chromium 134) | Reference for toolchain and platform choices |
| Elaine Gibson, Jérôme Duval (korli) | HaikuPorts libc++ port | Haiku support in libc++ (Apache-2.0 WITH LLVM-exception) |
| HaikuPorts | packages and recipes | fontconfig and Wayland packages used by the sysroot; recipe examples |
| FreeBSD and OpenBSD | `www/chromium` ports | System fontconfig approach, platform GN patterns |
| RenkuOS | RenkuOS kernel and libroot | Team jail sandbox APIs; kernel mutex patch `patches/haiku/0011` |
| KWin, Mutter | `xdg_toplevel_drag_v1` implementations | Semantics used for tab dragging in the bundled Wayland server (ideas only) |
| GTK | Wayland backend | Reference for Wayland client behaviour |
| SDL | Haiku dialogs | Reference for native dialogs |

Thanks also to the Haiku project for the kernel, Media Kit, `debug_server` and `notification_server`
sources; to x512 for the idea of using gdb as the system crash handler; to PulkoMandy, Trung Nguyen
(trungnt2910) and Jérôme Duval for the gdb port to Haiku; and to Kacper Kasper (Kapix), Augustin
Cavalier (waddlesplash) and KENZ for their contributions to the projects above.

## Licenses

- Chromium code, including this port's changes to it: BSD 3-clause.
- Bundled Wayland server: MIT, with `protocols/server-decoration.xml` under LGPL-2.1.
- Bundled libwayland: MIT.
- License texts shipped in the package: [`wayland-server/licenses/`](../wayland-server/licenses/).

No GPL or LGPL code is included in Chromium's BSD-licensed sources.
