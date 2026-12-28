#!/bin/bash
# 06-stage-portable.sh [--out DIR] [--help]
# Step 6 of the build (portable folder): assemble a runnable Chromium directory that can be copied
# to Haiku and started without installing an .hpkg package. Nothing is rebuilt.
#   --out DIR   output directory (default: $PORTABLE_OUT or $HAIKU_PORT/out/portable/chromium)
# The directory gets the same files as the package (packaging/make-hpkg.sh):
#   Chromium (Ninja output chrome, stripped, with application resources), *.pak, icudtl.dat,
#   snapshot_blob.bin, v8_context_snapshot.bin, locales/, libvk_swiftshader.so,
#   vk_swiftshader_icd.json, fonts.conf, chromium-notification-click (with its resources),
#   lib/libchromium_haiku_native.so, lib/libchromium_wayland_*.so* (bundled Wayland backend),
#   and chromium-webapp-launch.
# Application resources are attached with the Haiku host tools rc and xres, as in the package.
# Point to them with HAIKU_TOOLS, or HAIKU_SOURCE (see README.md).
# Env: CR (Chromium src), LOCALES (default "en-US ru").
set -euo pipefail
HAIKU_PORT=$(cd "$(dirname "$(readlink -f "$0")")/.." && pwd); . "$HAIKU_PORT/paths.sh"

OUT=${PORTABLE_OUT:-$HAIKU_PORT/out/portable/chromium}
while [ $# -gt 0 ]; do
  case "$1" in
    --out) [ $# -ge 2 ] || { echo "06-stage-portable.sh: --out needs a directory" >&2; exit 2; }; OUT=$2; shift 2 ;;
    --out=*) OUT=${1#--out=}; shift ;;
    -h|--help) sed -n "2,14p" "$0" | sed "s/^# \{0,1\}//"; exit 0 ;;
    *) echo "06-stage-portable.sh: unknown option: $1" >&2; exit 2 ;;
  esac
done
die() { echo "06-stage-portable.sh: $*" >&2; exit 1; }

P=$HAIKU_PORT
CR=${CR:-$CHROMIUM_SRC}; B=$CR/out/haiku-chrome
NS=$P/out/native-shim; WS=$P/out/wayland-server
LOCALES=${LOCALES:-en-US ru}
STRIP=$CR/third_party/llvm-build/Release+Asserts/bin/llvm-strip

if [ -z "${HAIKU_TOOLS:-}" ] && [ -n "$HAIKU_SOURCE" ]; then
  for g in "$HAIKU_SOURCE"/generated*; do
    [ -d "$g/objects/linux/x86_64/release/tools" ] && { HAIKU_TOOLS=$g/objects/linux/x86_64/release/tools; break; }
  done
fi
TOOLS=${HAIKU_TOOLS:-}
[ -n "$TOOLS" ] || { echo "Haiku host tools not found; set HAIKU_SOURCE to a Haiku source tree with built host tools, or set HAIKU_TOOLS (see README.md)" >&2; exit 1; }
tool() { if [ -x "$TOOLS/$1/$1" ]; then echo "$TOOLS/$1/$1"; elif [ -x "$TOOLS/$1" ]; then echo "$TOOLS/$1";
         else die "no host $1 in $TOOLS (set HAIKU_TOOLS or HAIKU_SOURCE)"; fi; }
RC=$(tool rc); XRES=$(tool xres)
export LD_LIBRARY_PATH=$TOOLS/../../../lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}

need=("$B/chrome" "$B/libvk_swiftshader.so" "$B/vk_swiftshader_icd.json" "$B/chrome_100_percent.pak"
      "$B/chrome_200_percent.pak" "$B/resources.pak" "$B/icudtl.dat" "$B/snapshot_blob.bin"
      "$NS/libchromium_haiku_native.so" "$NS/chromium-notification-click"
      "$WS/lib/libchromium_wayland_server_inproc.so" "$WS/lib/libchromium_wayland_client.so.0"
      "$WS/lib/libchromium_wayland_cursor.so.0" "$WS/lib/libchromium_wayland_egl.so.1"
      "$WS/lib/libchromium_wayland_server.so.0" "$P/packaging/fonts.conf" "$STRIP")
[ -f "$B/v8_context_snapshot.bin" ] && need+=("$B/v8_context_snapshot.bin")
for l in $LOCALES; do need+=("$B/locales/$l.pak"); done
for f in "${need[@]}"; do [ -e "$f" ] || die "missing $f"; done

case "$OUT" in ""|/) die "refusing output directory " ;; esac
rm -rf "$OUT"
mkdir -p "$OUT/lib" "$OUT/locales"
# Ninja still produces chrome; the portable folder ships that binary as Chromium.
# fonts.conf is found next to the executable, so no shell launcher is needed.
"$STRIP" -o "$OUT/Chromium" "$B/chrome"
cp "$B"/chrome_100_percent.pak "$B"/chrome_200_percent.pak "$B"/resources.pak "$B"/icudtl.dat "$B"/snapshot_blob.bin "$OUT/"
[ -f "$B/v8_context_snapshot.bin" ] && cp "$B/v8_context_snapshot.bin" "$OUT/"
for l in $LOCALES; do cp "$B/locales/$l.pak" "$OUT/locales/"; done
cp "$B/libvk_swiftshader.so" "$B/vk_swiftshader_icd.json" "$P/packaging/fonts.conf" "$OUT/"
cp "$NS/chromium-notification-click" "$OUT/"
cp -a "$WS"/lib/. "$OUT/lib/"
cp "$NS/libchromium_haiku_native.so" "$OUT/lib/"

T=$(mktemp -d "${TMPDIR:-/tmp}/chromium-portable.XXXXXX"); trap 'rm -rf "$T"' EXIT
"$RC" -o "$T/app.rsrc" "$P/native-shim/app.rdef"; "$XRES" -o "$OUT/Chromium" "$T/app.rsrc"
"$RC" -o "$T/click.rsrc" "$P/native-shim/notification_click_helper.rdef"
"$XRES" -o "$OUT/chromium-notification-click" "$T/click.rsrc"
L=$P/packaging/launchers
# shellcheck disable=SC2054,SC2016 # commas separate linker options; $ORIGIN is expanded by the loader
RPATH_FLAGS=(-Wl,--disable-new-dtags '-Wl,-rpath=$ORIGIN/lib:$ORIGIN:/boot/system/lib')
"$P/tools/hclang++" -std=c++17 -O2 -Wall -Wextra -Werror \
  "${RPATH_FLAGS[@]}" -o "$OUT/chromium-webapp-launch" "$L/chromium-webapp-launch.cpp" -lbe
"$RC" -o "$T/webapp.rsrc" "$L/chromium-webapp-launch.rdef"
"$XRES" -o "$OUT/chromium-webapp-launch" "$T/webapp.rsrc"

chmod 755 "$OUT/Chromium" "$OUT/chromium-notification-click" "$OUT/chromium-webapp-launch"
chmod -R a+rX,go-w "$OUT"
dynamic=$(readelf -d "$OUT/Chromium")
if [[ "$dynamic" == *libwayland-* ]]; then
  die "Chromium still has unprefixed libwayland- DT_NEEDED"
fi
echo "portable directory: $OUT ($(du -sh "$OUT" | cut -f1))"
echo "copy it to Haiku and run ./Chromium"
