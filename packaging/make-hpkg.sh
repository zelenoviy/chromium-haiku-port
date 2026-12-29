#!/bin/bash
# packaging/make-hpkg.sh [suffix] [revision]
#   e.g.  packaging/make-hpkg.sh         ->  out/packaging/chromium-159.0.8154.115-1-x86_64.hpkg
#         packaging/make-hpkg.sh rc1     ->  out/packaging/chromium-159.0.8154.115~rc1-1-x86_64.hpkg
# Builds the release package of the port from the current build outputs; nothing is rebuilt and no guest is needed:
#   Chromium (Ninja output chrome, stripped and renamed), *.pak, icudtl.dat, snapshot_blob.bin,
#                                                           v8_context_snapshot.bin, locales  <- $CHROMIUM_SRC/out/haiku-chrome
#   lib/libchromium_haiku_native.so, chromium-notification-click <- out/native-shim (native-shim/build-shim.sh); the
#                                                           library is dlopened from lib/ (patch 0112), the helper
#                                                           stays next to Chromium
#   lib/ (Wayland server + libwayland), licenses/wayland-server <- out/wayland-server (wayland-server/build-wayland-server.sh)
#   libvk_swiftshader.so, vk_swiftshader_icd.json <- next to Chromium (SwiftShader for WebGL, enabled by default)
# Application resources (native-shim/app.rdef, notification_click_helper.rdef) are attached with the host rc + xres of
# the Haiku build tree, as the deploy scripts do in the guest. .PackageInfo is packaging/chromium.PackageInfo.in
# with @VERSION@ = <chromium version> or <chromium version>~<suffix>. Layout as RChromium (prior art: renku rchromium make-hpkg.sh):
# apps/Chromium/, bin/chromium symlink, Deskbar menu entry. Stops if the Wayland server or the native shim is older than
# its sources (rebuild them first). The .hpkg is a build product and is never committed. Rerunnable.
# Env: CR (Chromium src, default $CHROMIUM_SRC), BUILD_DIR (default $CR/out/haiku-chrome),
#      HAIKU_TOOLS (host tools of the Haiku build tree),
#      LOCALES (default "en-US ru"), OUT (default $HAIKU_PORT/out/packaging),
#      HAIKU_SOURCE, HAIKU_LICENSES (see paths.sh).
HAIKU_PORT=$(cd "$(dirname "$(readlink -f "$0")")/.." && pwd); . "$HAIKU_PORT/paths.sh"
set -euo pipefail
SUFFIX=; REV=1
if [ $# -ge 1 ]; then
  if [[ $1 =~ ^[0-9]+$ && $# -eq 1 ]]; then
    REV=$1
  else
    SUFFIX=$1
    REV=${2:-1}
  fi
fi
if [[ -n $SUFFIX && ! $SUFFIX =~ ^[A-Za-z0-9_]+$ ]] || [[ ! $REV =~ ^[0-9]+$ ]]; then
  echo "usage: $0 [suffix, e.g. rc1] [revision, default 1]" >&2; exit 2; fi
P=$(cd "$(dirname "$0")/.." && pwd)
CR=${CR:-$CHROMIUM_SRC}; B=${BUILD_DIR:-$CR/out/haiku-chrome}
NS=$P/out/native-shim; WS=$P/out/wayland-server
OUT=${OUT:-$P/out/packaging}; LOCALES=${LOCALES:-en-US ru}
if [ -z "${HAIKU_TOOLS:-}" ] && [ -n "$HAIKU_SOURCE" ]; then
  for g in "$HAIKU_SOURCE"/generated*; do
    [ -d "$g/objects/linux/x86_64/release/tools" ] && { HAIKU_TOOLS=$g/objects/linux/x86_64/release/tools; break; }
  done
fi
TOOLS=${HAIKU_TOOLS:-}
[ -n "$TOOLS" ] || { echo "Haiku host tools not found; set HAIKU_SOURCE to a Haiku source tree with built host tools, or set HAIKU_TOOLS (see README.md)" >&2; exit 1; }
STRIP=$CR/third_party/llvm-build/Release+Asserts/bin/llvm-strip
tool() { if [ -x "$TOOLS/$1/$1" ]; then echo "$TOOLS/$1/$1"; elif [ -x "$TOOLS/$1" ]; then echo "$TOOLS/$1";
         else echo "no host $1 in $TOOLS (set HAIKU_TOOLS)" >&2; exit 1; fi; }
PKGTOOL=$(tool package); RC=$(tool rc); XRES=$(tool xres); RESATTR=$(tool resattr)
# host tools of the Haiku build link libbe_build.so etc. from the build tree
export LD_LIBRARY_PATH=$TOOLS/../../../lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}

need=("$B/chrome" "$B/libvk_swiftshader.so" "$B/vk_swiftshader_icd.json" "$B/chrome_100_percent.pak" "$B/chrome_200_percent.pak" "$B/resources.pak" "$B/icudtl.dat"
      "$B/snapshot_blob.bin" "$B/v8_context_snapshot.bin" "$NS/libchromium_haiku_native.so" "$NS/chromium-notification-click"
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
if [ -n "$SUFFIX" ]; then
  VERSION=$MAJOR.$MINOR.$BUILD.$PATCH~$SUFFIX
else
  VERSION=$MAJOR.$MINOR.$BUILD.$PATCH
fi

STAGE=$(mktemp -d "${TMPDIR:-/tmp}/chromium-hpkg.XXXXXX"); trap 'rm -rf "$STAGE"' EXIT
APP=$STAGE/apps/Chromium
mkdir -p "$APP/lib" "$APP/locales" "$APP/licenses/wayland-server" "$STAGE/bin" "$STAGE/data/deskbar/menu/Applications"
# Ninja still produces chrome; the package ships that binary as Chromium so
# Deskbar lists the running team as Chromium. Resources stay next to it.
"$STRIP" -o "$APP/Chromium" "$B/chrome"
STRIPPED_MD5=$(md5sum "$APP/Chromium" | cut -d' ' -f1)
cp "$B"/chrome_100_percent.pak "$B"/chrome_200_percent.pak "$B"/resources.pak "$B"/icudtl.dat "$B"/snapshot_blob.bin "$B"/v8_context_snapshot.bin "$APP/"
for l in $LOCALES; do cp "$B/locales/$l.pak" "$APP/locales/"; done
cp "$NS/chromium-notification-click" "$APP/"
"$STRIP" --strip-unneeded -o "$APP/libvk_swiftshader.so" "$B/libvk_swiftshader.so"
cp "$B/vk_swiftshader_icd.json" "$P/packaging/fonts.conf" "$APP/"
L=$P/packaging/launchers
# shellcheck disable=SC2054,SC2016 # commas separate linker options; $ORIGIN is expanded by the loader
RPATH_FLAGS=(-Wl,--disable-new-dtags '-Wl,-rpath=$ORIGIN/lib:$ORIGIN:/boot/system/lib')
HXX=(env -u CR "$P/tools/hclang++")
"${HXX[@]}" -std=c++17 -O2 -Wall -Wextra -Werror \
  "${RPATH_FLAGS[@]}" -o "$APP/chromium-webapp-launch" "$L/chromium-webapp-launch.cpp" -lbe
"$RC" -o "$STAGE/webapp.rsrc" "$L/chromium-webapp-launch.rdef"
"$XRES" -o "$APP/chromium-webapp-launch" "$STAGE/webapp.rsrc"
chmod 755 "$APP/chromium-webapp-launch"
cp -a "$WS/lib/." "$APP/lib/"; cp "$NS/libchromium_haiku_native.so" "$APP/lib/"; cp -a "$WS/licenses/." "$APP/licenses/wayland-server/"
"$RC" -o "$STAGE/app.rsrc" "$P/native-shim/app.rdef"
"$XRES" -o "$APP/Chromium" "$STAGE/app.rsrc"
"$RC" -o "$STAGE/click.rsrc" "$P/native-shim/notification_click_helper.rdef"
"$XRES" -o "$APP/chromium-notification-click" "$STAGE/click.rsrc"
rm -f "$STAGE"/*.rsrc
chmod 755 "$APP/Chromium" "$APP/chromium-notification-click"; chmod -R a+rX,go-w "$APP"
# Host package create stores Haiku attributes only when they exist on the staging
# files. Copy the application resources into those attributes so the installed
# package has BEOS:ICON / BEOS:APP_SIG on the read-only package filesystem.
for f in "$APP/Chromium" "$APP/chromium-notification-click" \
         "$APP/chromium-webapp-launch"; do
  "$RESATTR" -O -o "$f" "$f"
done
# Native Haiku applications also carry BEOS:TYPE = application/x-vnd.Be-elfexecutable
# (MIME string, 'MIMS'), as /boot/system/apps/WebPositive does.
ADDATTR=$(tool addattr)
for f in "$APP/Chromium" "$APP/chromium-notification-click" \
         "$APP/chromium-webapp-launch"; do
  "$ADDATTR" -t mime BEOS:TYPE application/x-vnd.Be-elfexecutable "$f"
done
dynamic=$(readelf -d "$APP/Chromium")
if [[ "$dynamic" == *libwayland-* ]]; then
  echo "ERROR: Chromium still has unprefixed libwayland- DT_NEEDED!" >&2
  readelf -d "$APP/Chromium" | grep 'NEEDED' >&2
  exit 1
fi
CHROME_MD5=$(md5sum "$APP/Chromium" | cut -d' ' -f1)
ln -s ../apps/Chromium/Chromium "$STAGE/bin/chromium"
ln -s ../../../../apps/Chromium/Chromium "$STAGE/data/deskbar/menu/Applications/Chromium"
sed "s/@VERSION@/$VERSION/g; s/@REVISION@/$REV/g" "$P/packaging/chromium.PackageInfo.in" > "$STAGE/.PackageInfo"
# the package tool wants every licence named in .PackageInfo as a text in data/licenses (texts: Haiku source tree)
LIC=${HAIKU_LICENSES:-${HAIKU_SOURCE:+$HAIKU_SOURCE/data/system/data/licenses}}
[ -n "$LIC" ] && [ -d "$LIC" ] || { echo "Haiku licence texts not found; set HAIKU_SOURCE or HAIKU_LICENSES (see README.md)" >&2; exit 1; }
mkdir -p "$STAGE/data/licenses"
sed -n '/^licenses/,/^}/p' "$STAGE/.PackageInfo" | grep '"' | tr -d '\t"' | while IFS= read -r l; do
  cp "$LIC/$l" "$STAGE/data/licenses/$l"; done

mkdir -p "$OUT"; PKG=$OUT/chromium-$VERSION-$REV-x86_64.hpkg; rm -f "$PKG"
"$PKGTOOL" create -C "$STAGE" "$PKG"
LIST=$("$PKGTOOL" list "$PKG")
for e in Chromium libchromium_wayland_server_inproc.so libchromium_wayland_client.so.0 libchromium_wayland_cursor.so.0 libchromium_wayland_egl.so.1 libchromium_wayland_server.so.0 libchromium_haiku_native.so chromium-notification-click chromium-webapp-launch resources.pak v8_context_snapshot.bin \
         libvk_swiftshader.so vk_swiftshader_icd.json fonts.conf; do
  grep -q "$e" <<<"$LIST" || { echo "package list lacks $e" >&2; exit 1; }; done
if grep -E '(^|[[:space:]])chrome$' <<<"$LIST" || grep -q 'Chromium (Native)' <<<"$LIST" || grep -q 'Chromium (Wayland)' <<<"$LIST"; then
  echo "package still contains chrome or an obsolete launcher" >&2
  exit 1
fi
echo "package:  $PKG"
echo "size:     $(stat -c %s "$PKG") bytes ($(du -h "$PKG" | cut -f1))"
echo "Chromium: md5 $CHROME_MD5 in package (with resources); stripped build md5 $STRIPPED_MD5"
echo "wayland:  libchromium_wayland_server_inproc.so md5 $(md5sum "$WS/lib/libchromium_wayland_server_inproc.so" | cut -d' ' -f1)"
