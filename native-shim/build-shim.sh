#!/bin/bash
# build-shim.sh [--deploy] : build libchromium_haiku_native.so (stage 6.2) and the notification click helper (6.2b) with the Haiku target clang + the
# sysroot's gcc 13 libstdc++ (same C++ runtime as libbe in the guest image; flags proven by the libbe probe,
# docs/notes/libbe-coexistence-probe.md). The C interface header comes from the Chromium tree
# (ui/haiku_native/haiku_native_api.h), so there is one copy. --deploy copies the library into lib/ next to Chromium
# on the Haiku system (HAIKU_SSH_HOST) (/boot/home/chr/lib, where Chromium dlopens it since patch 0112; an old copy next to Chromium is removed)
# and the click helper "chromium-notification-click" next to Chromium (its resources from
# notification_click_helper.rdef: signature application/x-vnd.Chromium-NotificationClick; rc + xres + mimeset
# in the guest). Rerunnable.
HAIKU_PORT=$(cd "$(dirname "$(readlink -f "$0")")/.." && pwd); . "$HAIKU_PORT/paths.sh"
set -euo pipefail
H=$(cd "$(dirname "$0")" && pwd); P=$HAIKU_PORT; CR=${CR:-$CHROMIUM158/src}
O=$P/out/native-shim; mkdir -p "$O"
# hclang++ reads CR as the directory that contains clang++. build.sh exports CR
# as the Chromium source root (gen-chrome.sh needs that). Pass the llvm bin
# only for the compiler invocation; -I still uses the source root.
SRC="$CR"
CLANG_BIN="$SRC/third_party/llvm-build/Release+Asserts/bin"
RPATH_FLAGS=(-Wl,--disable-new-dtags '-Wl,-rpath=$ORIGIN:$ORIGIN/lib:/boot/system/lib')
CR="$CLANG_BIN" "$P/tools/hclang++" -std=c++17 -O2 -g0 -fPIC -shared -frtti -fexceptions -fvisibility=hidden \
  -Wall -Wextra -Wno-unused-parameter -Werror \
  "${RPATH_FLAGS[@]}" \
  -I"$SRC" -o "$O/libchromium_haiku_native.so" "$H/haiku_native.cpp" -lbe -ltracker -lmedia -lgame -lbnetapi
# Exactly one exported entry point; BeAPI only as imports.
exp=$("$CLANG_BIN/llvm-nm" -D --defined-only "$O/libchromium_haiku_native.so" \
  | awk '$2 ~ /^[TDBR]$/ {print $3}' | grep -v -E '^(_init|_fini|__bss_start|_edata|_end|__dso_handle|_gSharedObjectHaikuABI|_gSharedObjectHaikuVersion)$' || true)
[ "$exp" = "haiku_native_get_api" ] || { echo "unexpected exports: $exp" >&2; exit 1; }
CR="$CLANG_BIN" "$P/tools/hclang++" -std=c++17 -O2 -g0 -frtti -fexceptions -Wall -Wextra -Werror \
  "${RPATH_FLAGS[@]}" \
  -o "$O/chromium-notification-click" "$H/notification_click_helper.cpp" -lbe
echo "built $O/chromium-notification-click ($(stat -c %s "$O/chromium-notification-click") bytes)"
echo "built $O/libchromium_haiku_native.so ($(stat -c %s "$O/libchromium_haiku_native.so") bytes)"
if [ "${1:-}" = "--deploy" ]; then
  ssh -n "$HAIKU_SSH_HOST" 'mkdir -p /boot/home/chr/lib'
  scp -q "$O/libchromium_haiku_native.so" "$HAIKU_SSH_HOST":/boot/home/chr/lib/libchromium_haiku_native.so.new
  ssh -n "$HAIKU_SSH_HOST" 'cd /boot/home/chr && mv -f lib/libchromium_haiku_native.so.new lib/libchromium_haiku_native.so \
    && rm -f libchromium_haiku_native.so'
  scp -q "$O/chromium-notification-click" "$HAIKU_SSH_HOST":/boot/home/chr/chromium-notification-click.new
  scp -q "$H/notification_click_helper.rdef" "$HAIKU_SSH_HOST":/boot/home/chr/notification_click_helper.rdef
  ssh -n "$HAIKU_SSH_HOST" 'set -e; cd /boot/home/chr && chmod +x chromium-notification-click.new \
    && rc -o notification_click_helper.rsrc notification_click_helper.rdef \
    && xres -o chromium-notification-click.new notification_click_helper.rsrc \
    && mv -f chromium-notification-click.new chromium-notification-click && mimeset -f chromium-notification-click \
    && catattr BEOS:APP_SIG chromium-notification-click | tail -1'
  echo "deployed to $HAIKU_SSH_HOST:/boot/home/chr"
fi
