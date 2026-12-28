#!/bin/bash
# packaging/make-hpkg.sh <suffix> [revision]
#   e.g.  packaging/make-hpkg.sh test2   ->  out/packaging/chromium_test-159.0.8154.115~test2-1-x86_64.hpkg
# Builds the TEST package of the port from the current build outputs; nothing is rebuilt and no guest is needed:
#   chrome, *.pak, icudtl.dat, snapshot_blob.bin, locales  <- $CHROMIUM158/src/out/haiku-chrome (chrome stripped, as
#                                                           gn-work/deploy-chrome.sh does)
#   lib/libchromium_haiku_native.so, chromium-notification-click <- out/native-shim (native-shim/build-shim.sh); the
#                                                           library is dlopened from lib/ (patch 0112), the helper
#                                                           stays next to chrome
#   lib/ (Wayland server + libwayland), licenses/wayland-server <- out/wayland-server (wayland-server/build-wayland-server.sh)
#   libvk_swiftshader.so, vk_swiftshader_icd.json <- next to chrome (SwiftShader for WebGL, enabled by default)
#   "Chromium (Native)", "Chromium (Wayland)" <- packaging/launchers (native B_ARGV_ONLY programs with the Chromium icon;
#                                                           they start chrome with --ozone-platform=haiku / =wayland)
# Application resources (native-shim/app.rdef, notification_click_helper.rdef) are attached with the host rc + xres of
# the Haiku build tree, as the deploy scripts do in the guest. .PackageInfo is packaging/chromium_test.PackageInfo.in
# with @VERSION@ = <chromium version>~<suffix>. Layout as RChromium (prior art: renku rchromium make-hpkg.sh):
# apps/Chromium/, bin/chromium symlink, Deskbar menu entry. Stops if the Wayland server or the native shim is older than
# its sources (rebuild them first). The .hpkg is a build product and is never committed. Rerunnable.
# Env: CR (Chromium src, default $CHROMIUM158/src), HAIKU_TOOLS (host tools of the Haiku build tree),
#      LOCALES (default "en-US ru"), OUT (default $HAIKU_PORT/out/packaging).
HAIKU_PORT=$(cd "$(dirname "$(readlink -f "$0")")/.." && pwd); . "$HAIKU_PORT/paths.sh"
set -euo pipefail
SUFFIX=${1:-}; REV=${2:-1}
if [[ ! $SUFFIX =~ ^[A-Za-z0-9_]+$ || ! $REV =~ ^[0-9]+$ ]]; then
  echo "usage: $0 <suffix, e.g. test2> [revision, default 1]" >&2; exit 2; fi
P=$(cd "$(dirname "$0")/.." && pwd)
CR=${CR:-$CHROMIUM158/src}; B=$CR/out/haiku-chrome
NS=$P/out/native-shim; WS=$P/out/wayland-server
OUT=${OUT:-$P/out/packaging}; LOCALES=${LOCALES:-en-US ru}
if [ -z "${HAIKU_TOOLS:-}" ] && [ -n "$HAIKU_SOURCE" ]; then
  for g in "$HAIKU_SOURCE"/generated*; do
    [ -d "$g/objects/linux/x86_64/release/tools" ] && { HAIKU_TOOLS=$g/objects/linux/x86_64/release/tools; break; }
  done
fi
TOOLS=${HAIKU_TOOLS:-$HAIKU_CUSTOM/generated-vm.x86_64/objects/linux/x86_64/release/tools}
STRIP=$CR/third_party/llvm-build/Release+Asserts/bin/llvm-strip
tool() { if [ -x "$TOOLS/$1/$1" ]; then echo "$TOOLS/$1/$1"; elif [ -x "$TOOLS/$1" ]; then echo "$TOOLS/$1";
         else echo "no host $1 in $TOOLS (set HAIKU_TOOLS)" >&2; exit 1; fi; }
PKGTOOL=$(tool package); RC=$(tool rc); XRES=$(tool xres)
# host tools of the Haiku build link libbe_build.so etc. from the build tree
export LD_LIBRARY_PATH=$TOOLS/../../../lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}

need=("$B/chrome" "$B/libvk_swiftshader.so" "$B/vk_swiftshader_icd.json" "$B/chrome_100_percent.pak" "$B/chrome_200_percent.pak" "$B/resources.pak" "$B/icudtl.dat"
      "$B/snapshot_blob.bin" "$NS/libchromium_haiku_native.so" "$NS/chromium-notification-click"
      "$WS/lib/libchromium_wayland_server_inproc.so" "$WS/lib/libchromium_wayland_client.so.0" "$WS/lib/libchromium_wayland_cursor.so.0"
      "$WS/lib/libchromium_wayland_egl.so.1" "$WS/lib/libchromium_wayland_server.so.0" "$WS/licenses" "$P/packaging/fonts.conf" "$STRIP")
for l in $LOCALES; do need+=("$B/locales/$l.pak"); done
for f in "${need[@]}"; do [ -e "$f" ] || { echo "missing $f" >&2; exit 1; }; done
stale=$(find "$P/patches/wayland-server" "$P/patches/wayland-x547" "$P/wayland-server" -type f -newer "$WS/lib/libchromium_wayland_server_inproc.so" 2>/dev/null | head -3 || true)
[ -z "$stale" ] || { echo "Wayland server older than $stale: run wayland-server/build-wayland-server.sh" >&2; exit 1; }
stale=$(find "$P/native-shim" "$CR/ui/haiku_native" -name '*.cpp' -newer "$NS/libchromium_haiku_native.so" -o -name '*.h' \
        -newer "$NS/libchromium_haiku_native.so" 2>/dev/null | head -3 || true)
[ -z "$stale" ] || { echo "native shim older than $stale: run native-shim/build-shim.sh" >&2; exit 1; }

eval "$(sed -n 's/^\(MAJOR\|MINOR\|BUILD\|PATCH\)=\([0-9]*\)$/\1=\2/p' "$CR/chrome/VERSION")"
VERSION=$MAJOR.$MINOR.$BUILD.$PATCH~$SUFFIX

STAGE=$(mktemp -d "${TMPDIR:-/tmp}/chromium-hpkg.XXXXXX"); trap 'rm -rf "$STAGE"' EXIT
APP=$STAGE/apps/Chromium
mkdir -p "$APP/lib" "$APP/locales" "$APP/licenses/wayland-server" "$STAGE/bin" "$STAGE/data/deskbar/menu/Applications"
"$STRIP" -o "$APP/chrome" "$B/chrome"
STRIPPED_MD5=$(md5sum "$APP/chrome" | cut -d' ' -f1)
cp "$B"/chrome_100_percent.pak "$B"/chrome_200_percent.pak "$B"/resources.pak "$B"/icudtl.dat "$B"/snapshot_blob.bin "$APP/"
for l in $LOCALES; do cp "$B/locales/$l.pak" "$APP/locales/"; done
cp "$NS/chromium-notification-click" "$APP/"
cp "$B/libvk_swiftshader.so" "$B/vk_swiftshader_icd.json" "$P/packaging/fonts.conf" "$APP/"
# launchers: built here from packaging/launchers, resources attached with the host rc + xres
L=$P/packaging/launchers
"$P/tools/hclang++" -std=c++17 -O2 -Wall -Wextra -Werror -DCHROMIUM_OZONE_PLATFORM=\"haiku\" \
  -o "$APP/Chromium (Native)" "$L/chromium-launcher.cpp"
"$RC" -o "$STAGE/launcher.rsrc" "$L/chromium-haiku.rdef"; "$XRES" -o "$APP/Chromium (Native)" "$STAGE/launcher.rsrc"
chmod 755 "$APP/Chromium (Native)"
"$P/tools/hclang++" -std=c++17 -O2 -Wall -Wextra -Werror -DCHROMIUM_OZONE_PLATFORM=\"wayland\" \
  -o "$APP/Chromium (Wayland)" "$L/chromium-launcher.cpp"
"$RC" -o "$STAGE/launcher.rsrc" "$L/chromium-wayland.rdef"; "$XRES" -o "$APP/Chromium (Wayland)" "$STAGE/launcher.rsrc"
chmod 755 "$APP/Chromium (Wayland)"
cp -a "$WS/lib/." "$APP/lib/"; cp "$NS/libchromium_haiku_native.so" "$APP/lib/"; cp -a "$WS/licenses/." "$APP/licenses/wayland-server/"
"$RC" -o "$STAGE/app.rsrc" "$P/native-shim/app.rdef"; "$XRES" -o "$APP/chrome" "$STAGE/app.rsrc"
"$RC" -o "$STAGE/click.rsrc" "$P/native-shim/notification_click_helper.rdef"
"$XRES" -o "$APP/chromium-notification-click" "$STAGE/click.rsrc"
rm -f "$STAGE"/*.rsrc
chmod 755 "$APP/chrome" "$APP/chromium-notification-click"; chmod -R a+rX,go-w "$APP"
if readelf -d "$APP/chrome" | grep -q 'libwayland-'; then
  echo "ERROR: chrome still has unprefixed libwayland- DT_NEEDED!" >&2
  readelf -d "$APP/chrome" | grep 'NEEDED' >&2
  exit 1
fi
CHROME_MD5=$(md5sum "$APP/chrome" | cut -d' ' -f1)
ln -s ../apps/Chromium/chrome "$STAGE/bin/chromium"
ln -s "../../../../apps/Chromium/Chromium (Native)" "$STAGE/data/deskbar/menu/Applications/Chromium (Native)"
ln -s "../../../../apps/Chromium/Chromium (Wayland)" "$STAGE/data/deskbar/menu/Applications/Chromium (Wayland)"
sed "s/@VERSION@/$VERSION/g; s/@REVISION@/$REV/g" "$P/packaging/chromium_test.PackageInfo.in" > "$STAGE/.PackageInfo"
# the package tool wants every licence named in .PackageInfo as a text in data/licenses (texts: Haiku source tree)
LIC=${HAIKU_LICENSES:-${HAIKU_SOURCE:-$HAIKU_CUSTOM/haiku}/data/system/data/licenses}
mkdir -p "$STAGE/data/licenses"
sed -n '/^licenses/,/^}/p' "$STAGE/.PackageInfo" | grep '"' | tr -d '\t"' | while IFS= read -r l; do
  cp "$LIC/$l" "$STAGE/data/licenses/$l"; done

mkdir -p "$OUT"; PKG=$OUT/chromium_test-$VERSION-$REV-x86_64.hpkg; rm -f "$PKG"
"$PKGTOOL" create -C "$STAGE" "$PKG"
LIST=$("$PKGTOOL" list "$PKG")
for e in chrome libchromium_wayland_server_inproc.so libchromium_wayland_client.so.0 libchromium_wayland_cursor.so.0 libchromium_wayland_egl.so.1 libchromium_wayland_server.so.0 libchromium_haiku_native.so chromium-notification-click resources.pak \
         libvk_swiftshader.so vk_swiftshader_icd.json fonts.conf "Chromium (Native)" "Chromium (Wayland)"; do
  grep -q "$e" <<<"$LIST" || { echo "package list lacks $e" >&2; exit 1; }; done
echo "package:  $PKG"
echo "size:     $(stat -c %s "$PKG") bytes ($(du -h "$PKG" | cut -f1))"
echo "chrome:   md5 $CHROME_MD5 in package (with resources); stripped build md5 $STRIPPED_MD5"
echo "wayland:  libchromium_wayland_server_inproc.so md5 $(md5sum "$WS/lib/libchromium_wayland_server_inproc.so" | cut -d' ' -f1)"
