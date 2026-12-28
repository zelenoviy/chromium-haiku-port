#!/bin/bash
# 04-build-native-shim.sh [--with-wayland] [--help]
# Step 4 of the build: build the out-of-tree Be API shim with native-shim/build-shim.sh:
#   out/native-shim/libchromium_haiku_native.so   loaded by chrome for windows, dialogs, audio, ...
#   out/native-shim/chromium-notification-click  helper that handles clicks on notifications
#   --with-wayland  also build the bundled Wayland fallback (needed for the package and for
#                   --ozone-platform=wayland): clones the pinned X547/wayland and
#                   X547/wayland-server into $HAIKU_REFS if missing and runs
#                   wayland-server/build-wayland-server.sh, which applies patches/wayland-*
#                   and writes out/wayland-server/.
# Needs the patched Chromium tree (for the shim interface header and the clang toolchain) and the
# sysroot from step 3.
set -euo pipefail
HAIKU_PORT=$(cd "$(dirname "$(readlink -f "$0")")/.." && pwd); . "$HAIKU_PORT/paths.sh"

wayland=0
for a in "$@"; do
  case "$a" in
    --with-wayland) wayland=1 ;;
    -h|--help) sed -n '2,12p' "$0" | sed 's/^# \{0,1\}//'; exit 0 ;;
    *) echo "04-build-native-shim.sh: unknown option: $a" >&2; exit 2 ;;
  esac
done
die() { echo "04-build-native-shim.sh: $*" >&2; exit 1; }

[ -f "$CHROMIUM_SRC/ui/haiku_native/haiku_native_api.h" ] \
  || die "$CHROMIUM_SRC/ui/haiku_native/haiku_native_api.h is missing; apply the patches first (scripts/02-apply-patches.sh)"
[ -x "$CHROMIUM_SRC/third_party/llvm-build/Release+Asserts/bin/clang++" ] \
  || die "Chromium's clang is missing in $CHROMIUM_SRC; run scripts/01-fetch-chromium.sh (gclient runhooks)"
[ -d "$HAIKU_SYSROOT/boot/system/develop/headers" ] || die "sysroot $HAIKU_SYSROOT is missing; run scripts/03-build-sysroot.sh"

CR=$CHROMIUM_SRC "$HAIKU_PORT/native-shim/build-shim.sh"

if [ $wayland = 1 ]; then
  mkdir -p "$HAIKU_REFS"
  [ -d "$HAIKU_REFS/wayland-x547/.git" ] \
    || git clone https://github.com/X547/wayland.git "$HAIKU_REFS/wayland-x547"
  [ -d "$HAIKU_REFS/wayland-server-x547/.git" ] \
    || git clone https://github.com/X547/wayland-server.git "$HAIKU_REFS/wayland-server-x547"
  CR=$CHROMIUM_SRC "$HAIKU_PORT/wayland-server/build-wayland-server.sh"
fi
echo "next: scripts/05-build-chrome.sh"
