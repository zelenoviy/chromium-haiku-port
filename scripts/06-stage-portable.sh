#!/bin/bash
# 06-stage-portable.sh [--out DIR] [--help]
# Step 6 of the build (portable folder): assemble a runnable Chromium directory that can be copied
# to Haiku and started without installing an .hpkg package. Nothing is rebuilt.
#   --out DIR   output directory (default: $PORTABLE_OUT or $HAIKU_PORT/out/portable/chromium)
# The directory gets the same files as the package (packaging/make-hpkg.sh):
#   chrome (stripped, with application resources), *.pak, icudtl.dat, snapshot_blob.bin,
#   v8_context_snapshot.bin, locales/, libvk_swiftshader.so, vk_swiftshader_icd.json, fonts.conf,
#   chromium-notification-click (with its resources), lib/libchromium_haiku_native.so,
#   lib/libchromium_wayland_*.so* (bundled Wayland backend), the launchers "Chromium (Native)" and
#   "Chromium (Wayland)", and a shell launcher "chromium".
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
TOOLS=${HAIKU_TOOLS:-$HAIKU_CUSTOM/generated-vm.x86_64/objects/linux/x86_64/release/tools}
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
"$STRIP" -o "$OUT/chrome" "$B/chrome"
cp "$B"/chrome_100_percent.pak "$B"/chrome_200_percent.pak "$B"/resources.pak "$B"/icudtl.dat "$B"/snapshot_blob.bin "$OUT/"
[ -f "$B/v8_context_snapshot.bin" ] && cp "$B/v8_context_snapshot.bin" "$OUT/"
for l in $LOCALES; do cp "$B/locales/$l.pak" "$OUT/locales/"; done
cp "$B/libvk_swiftshader.so" "$B/vk_swiftshader_icd.json" "$P/packaging/fonts.conf" "$OUT/"
cp "$NS/chromium-notification-click" "$OUT/"
cp -a "$WS"/lib/. "$OUT/lib/"
cp "$NS/libchromium_haiku_native.so" "$OUT/lib/"

T=$(mktemp -d "${TMPDIR:-/tmp}/chromium-portable.XXXXXX"); trap "rm -rf \"$T\"" EXIT
"$RC" -o "$T/app.rsrc" "$P/native-shim/app.rdef"; "$XRES" -o "$OUT/chrome" "$T/app.rsrc"
"$RC" -o "$T/click.rsrc" "$P/native-shim/notification_click_helper.rdef"
"$XRES" -o "$OUT/chromium-notification-click" "$T/click.rsrc"
L=$P/packaging/launchers
for pair in "haiku:Chromium (Native):chromium-haiku.rdef" "wayland:Chromium (Wayland):chromium-wayland.rdef"; do
  platform=${pair%%:*}; rest=${pair#*:}; name=${rest%%:*}; rdef=${rest#*:}
  "$P/tools/hclang++" -std=c++17 -O2 -Wall -Wextra -Werror -DCHROMIUM_OZONE_PLATFORM=\"$platform\" \
    -o "$OUT/$name" "$L/chromium-launcher.cpp"
  "$RC" -o "$T/launcher.rsrc" "$L/$rdef"; "$XRES" -o "$OUT/$name" "$T/launcher.rsrc"
done

cat > "$OUT/chromium" <<'LAUNCHER'
#!/bin/sh
# Starts chrome from this directory with the native Haiku backend.
# Haiku finds the bundled libraries in ./lib through the RUNPATH $ORIGIN/lib of chrome.
DIR=$(dirname "$(realpath "$0")")
[ -n "${FONTCONFIG_FILE:-}" ] || export FONTCONFIG_FILE="$DIR/fonts.conf"
# Only needed if the runtime_loader does not search /boot/system/lib for this binary;
# keep the system library directory in the list so nothing else stops resolving.
case ":${LIBRARY_PATH:-}:" in
  *":$DIR/lib:"*) ;;
  *) export LIBRARY_PATH="$DIR/lib:/boot/system/lib${LIBRARY_PATH:+:$LIBRARY_PATH}" ;;
esac
exec "$DIR/chrome" "$@"
LAUNCHER

chmod 755 "$OUT/chrome" "$OUT/chromium" "$OUT/chromium-notification-click" "$OUT/Chromium (Native)" "$OUT/Chromium (Wayland)"
chmod -R a+rX,go-w "$OUT"
if readelf -d "$OUT/chrome" | grep -q "libwayland-"; then
  die "chrome still has unprefixed libwayland- DT_NEEDED"
fi
echo "portable directory: $OUT ($(du -sh "$OUT" | cut -f1))"
echo "copy it to Haiku and run ./chromium, or \"Chromium (Native)\" / \"Chromium (Wayland)\""
