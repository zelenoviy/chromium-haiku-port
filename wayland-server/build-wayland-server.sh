#!/bin/bash
# build-wayland-server.sh [--deploy]: cross-build our patched Wayland stack with private Chromium-prefixed SONAMEs
# so chrome ALWAYS loads our bundled libraries from ./lib/ and NEVER collides with system HaikuPorts wayland packages:
#   - libchromium_wayland_server.so.0       (from $REFS/wayland-x547 @ LIBWAYLAND-PIN)
#   - libchromium_wayland_client.so.0       (from $REFS/wayland-x547 @ LIBWAYLAND-PIN + patches/wayland-x547/*.patch)
#   - libchromium_wayland_cursor.so.0       (from $REFS/wayland-x547 @ LIBWAYLAND-PIN)
#   - libchromium_wayland_egl.so.1          (from $REFS/wayland-x547 @ LIBWAYLAND-PIN)
#   - libchromium_wayland_server_inproc.so  (from $REFS/wayland-server-x547 @ UPSTREAM-PIN + patches/wayland-server/*.patch)
# Also generates link-time .so symlinks in out/wayland-server/dev-lib/ (symlinked into $SR/boot/system/develop/lib/chromium-wayland)
# and pkg-config overrides in out/wayland-server/pkgconfig/ used by tools/haiku-pkg-config. Rerunnable.
HAIKU_PORT=$(cd "$(dirname "$(readlink -f "$0")")/.." && pwd); . "$HAIKU_PORT/paths.sh"
set -euo pipefail
P=$HAIKU_PORT; H=$P/wayland-server; W=$WAYLAND_BUILD; O=$P/out/wayland-server
CR=${CR:-$CHROMIUM_SRC}; SR=${SR:-$HAIKU_SYSROOT}
CLANG=$CR/third_party/llvm-build/Release+Asserts/bin/clang
PIN=$(awk '$1!~/^#/ && NF {print $1; exit}' "$H/UPSTREAM-PIN")
WLPIN=$(awk '$1!~/^#/ && NF {print $1; exit}' "$H/LIBWAYLAND-PIN")
# Fetch the pinned sources when this script is run without scripts/04-build-native-shim.sh.
for pair in wayland:wayland-x547 wayland-server:wayland-server-x547; do
  name=${pair%%:*}; dir=$REFS/${pair#*:}
  if [ ! -d "$dir/.git" ]; then
    mkdir -p "$REFS"
    git clone -q "https://github.com/X547/$name.git" "$dir"
  fi
done

mkdir -p "$W" "$O/lib" "$O/dev-lib" "$O/pkgconfig"

# Remove any legacy unprefixed filenames from out/wayland-server/lib
rm -f "$O/wayland-server-inproc.so" "$O/lib/wayland-server-inproc.so" "$O/lib"/libwayland-*.so*

# --- Step 1: Prepare wayland-x547 source & native wayland-scanner ---
if [ ! -d "$W/wayland-src/.git" ]; then git clone -q "$REFS/wayland-x547" "$W/wayland-src"; fi
cd "$W/wayland-src"
git am --abort >/dev/null 2>&1 || true
git checkout -q -f --detach "$WLPIN"; git clean -fdq
shopt -s nullglob; WLPATCHES=("$P"/patches/wayland-x547/*.patch)
if [ ${#WLPATCHES[@]} -gt 0 ]; then git -c user.name="${GIT_COMMITTER_NAME:-haiku-port}" -c user.email="${GIT_COMMITTER_EMAIL:-haiku-port@localhost}" am -q "${WLPATCHES[@]}"; fi

WL=$W/wayland-src
mkdir -p "$W/scanner"
sed -e 's/@WAYLAND_VERSION@/1.21.90/' -e 's/@WAYLAND_VERSION_MAJOR@/1/' -e 's/@WAYLAND_VERSION_MINOR@/21/' \
    -e 's/@WAYLAND_VERSION_MICRO@/90/' "$WL/src/wayland-version.h.in" > "$W/scanner/wayland-version.h"
gcc -O1 -DHAVE_CONFIG_H=0 -I"$W/scanner" -I"$WL/src" "$WL/src/scanner.c" "$WL/src/wayland-util.c" -lexpat -o "$W/scanner/wayland-scanner"
SC=$W/scanner/wayland-scanner

# --- Step 2: Cross-build libchromium_wayland_{server,client,cursor,egl} ---
WG=$W/wl-gen; rm -rf "$WG"; mkdir -p "$WG/src"
cat > "$WG/config.h" <<'CFGEOF'
#define PACKAGE "wayland"
#define PACKAGE_VERSION "1.21.90"
#define HAVE_ACCEPT4 1
#define HAVE_MKOSTEMP 1
#define HAVE_POSIX_FALLOCATE 1
#define HAVE_STRNDUP 1
#define HAVE_XUCRED_CR_PID 0
#define HAVE_BROKEN_MSG_CMSG_CLOEXEC 0
CFGEOF
cp "$W/scanner/wayland-version.h" "$WG/src/wayland-version.h"
"$SC" -s server-header "$WL/protocol/wayland.xml" "$WG/src/wayland-server-protocol.h"
"$SC" -s server-header -c "$WL/protocol/wayland.xml" "$WG/src/wayland-server-protocol-core.h"
"$SC" -s client-header "$WL/protocol/wayland.xml" "$WG/src/wayland-client-protocol.h"
"$SC" -s client-header -c "$WL/protocol/wayland.xml" "$WG/src/wayland-client-protocol-core.h"
"$SC" -s public-code "$WL/protocol/wayland.xml" "$WG/src/wayland-protocol.c"

WLCFLAGS=(--target=x86_64-unknown-haiku --sysroot="$SR" -std=c99 -O2 -g0 -fPIC -fvisibility=hidden
  -D_POSIX_C_SOURCE=200809L -Wno-unused-parameter -Wno-incompatible-function-pointer-types -Wno-incompatible-pointer-types -Wno-macro-redefined -Wno-visibility -I"$WG" -I"$WG/src" -I"$WL" -I"$WL/src"
  -I"$SR/boot/system/develop/headers")

for f in wayland-util.c connection.c wayland-os.c wayland-server.c wayland-shm.c event-loop.c wayland-client.c; do
  "$CLANG" "${WLCFLAGS[@]}" -c "$WL/src/$f" -o "$WG/${f%.c}.o" &
done
"$CLANG" "${WLCFLAGS[@]}" -c "$WG/src/wayland-protocol.c" -o "$WG/wayland-protocol.o" &
for f in wayland-cursor.c os-compatibility.c xcursor.c; do
  "$CLANG" "${WLCFLAGS[@]}" -DICONDIR='"/boot/system/data/icons"' -I"$WL/cursor" -c "$WL/cursor/$f" -o "$WG/${f%.c}.o" &
done
"$CLANG" "${WLCFLAGS[@]}" -I"$WL/egl" -c "$WL/egl/wayland-egl.c" -o "$WG/wayland-egl.o" &
wait

# shellcheck disable=SC2016 # $ORIGIN is expanded by the loader
WLLDFLAGS=(--target=x86_64-unknown-haiku --sysroot="$SR" -fuse-ld=lld -shared -fPIC '-Wl,-rpath=$ORIGIN')
"$CLANG" "${WLLDFLAGS[@]}" -Wl,-soname,libchromium_wayland_server.so.0 \
  -o "$O/lib/libchromium_wayland_server.so.0" \
  "$WG/wayland-util.o" "$WG/connection.o" "$WG/wayland-os.o" "$WG/wayland-protocol.o" \
  "$WG/wayland-server.o" "$WG/wayland-shm.o" "$WG/event-loop.o" \
  -lnetwork -lffi

"$CLANG" "${WLLDFLAGS[@]}" -Wl,-soname,libchromium_wayland_client.so.0 \
  -o "$O/lib/libchromium_wayland_client.so.0" \
  "$WG/wayland-util.o" "$WG/connection.o" "$WG/wayland-os.o" "$WG/wayland-protocol.o" \
  "$WG/wayland-client.o" \
  -lnetwork -lffi

ln -sf "../lib/libchromium_wayland_server.so.0" "$O/dev-lib/libchromium_wayland_server.so"
ln -sf "../lib/libchromium_wayland_client.so.0" "$O/dev-lib/libchromium_wayland_client.so"

"$CLANG" "${WLLDFLAGS[@]}" -Wl,-soname,libchromium_wayland_cursor.so.0 \
  -o "$O/lib/libchromium_wayland_cursor.so.0" \
  "$WG/wayland-cursor.o" "$WG/os-compatibility.o" "$WG/xcursor.o" \
  -L"$O/dev-lib" -lchromium_wayland_client

"$CLANG" "${WLLDFLAGS[@]}" -Wl,-soname,libchromium_wayland_egl.so.1 \
  -o "$O/lib/libchromium_wayland_egl.so.1" \
  "$WG/wayland-egl.o"

ln -sf "../lib/libchromium_wayland_cursor.so.0" "$O/dev-lib/libchromium_wayland_cursor.so"
ln -sf "../lib/libchromium_wayland_egl.so.1" "$O/dev-lib/libchromium_wayland_egl.so"

# Expose dev-lib under sysroot so Chromium pkg-config.py preserves -L without double-prefixing sysroot
ln -sfn "$O/dev-lib" "$SR/boot/system/develop/lib/chromium-wayland"

cat > "$O/pkgconfig/wayland-client.pc" <<'PCEOF'
prefix=/boot/system
includedir=${prefix}/develop/headers
libdir=${prefix}/develop/lib/chromium-wayland
Name: Wayland Client (Chromium private)
Description: Wayland client side library (Chromium private SONAME)
Version: 1.21.90
Requires.private: libffi
Libs: -L${libdir} -lchromium_wayland_client
Libs.private: -lnetwork
Cflags: -I${includedir}
PCEOF
cat > "$O/pkgconfig/wayland-cursor.pc" <<'PCEOF'
prefix=/boot/system
includedir=${prefix}/develop/headers
libdir=${prefix}/develop/lib/chromium-wayland
Name: Wayland Cursor (Chromium private)
Description: Wayland cursor helper library (Chromium private SONAME)
Version: 1.21.90
Requires.private: wayland-client
Libs: -L${libdir} -lchromium_wayland_cursor
Cflags: -I${includedir}
PCEOF
cat > "$O/pkgconfig/wayland-egl.pc" <<'PCEOF'
prefix=/boot/system
includedir=${prefix}/develop/headers
libdir=${prefix}/develop/lib/chromium-wayland
Name: wayland-egl (Chromium private)
Description: Frontend wayland-egl library (Chromium private SONAME)
Version: 18.1.0
Requires: wayland-client
Libs: -L${libdir} -lchromium_wayland_egl
Cflags: -I${includedir}
PCEOF
cat > "$O/pkgconfig/wayland-server.pc" <<'PCEOF'
prefix=/boot/system
includedir=${prefix}/develop/headers
libdir=${prefix}/develop/lib/chromium-wayland
Name: Wayland Server (Chromium private)
Description: Server side implementation of the Wayland protocol (Chromium private SONAME)
Version: 1.21.90
Requires.private: libffi
Libs: -L${libdir} -lchromium_wayland_server
Libs.private: -lnetwork
Cflags: -I${includedir}
PCEOF

# --- Step 3: Cross-build libchromium_wayland_server_inproc.so ---
if [ ! -d "$W/src/.git" ]; then git clone -q "$REFS/wayland-server-x547" "$W/src"; fi
cd "$W/src"
git am --abort >/dev/null 2>&1 || true
git checkout -q -f --detach "$PIN"; git clean -fdq
shopt -s nullglob; PATCHES=("$P"/patches/wayland-server/*.patch)
if [ ${#PATCHES[@]} -gt 0 ]; then git -c user.name="${GIT_COMMITTER_NAME:-haiku-port}" -c user.email="${GIT_COMMITTER_EMAIL:-haiku-port@localhost}" am -q "${PATCHES[@]}"; fi

G=$W/gen; rm -rf "$G"; mkdir -p "$G"
PD=$SR/boot/system/data/wayland-protocols
declare -A CP=( [xdg-shell]=$PD/stable/xdg-shell/xdg-shell.xml [presentation-time]=$PD/stable/presentation-time/presentation-time.xml
  [viewporter]=$PD/stable/viewporter/viewporter.xml [xdg-activation-v1]=$PD/staging/xdg-activation/xdg-activation-v1.xml
  [xdg-toplevel-drag-v1]=$PD/staging/xdg-toplevel-drag/xdg-toplevel-drag-v1.xml
  [text-input-unstable-v3]=$PD/unstable/text-input/text-input-unstable-v3.xml [server-decoration]=$W/src/protocols/server-decoration.xml
  [cursor-shape-v1]=$PD/staging/cursor-shape/cursor-shape-v1.xml [fractional-scale-v1]=$PD/staging/fractional-scale/fractional-scale-v1.xml
  [tablet-unstable-v2]=$PD/unstable/tablet/tablet-unstable-v2.xml [ext-idle-notify-v1]=$PD/staging/ext-idle-notify/ext-idle-notify-v1.xml
  [pointer-constraints-unstable-v1]=$PD/unstable/pointer-constraints/pointer-constraints-unstable-v1.xml
  [relative-pointer-unstable-v1]=$PD/unstable/relative-pointer/relative-pointer-unstable-v1.xml
  [xdg-decoration-unstable-v1]=$PD/unstable/xdg-decoration/xdg-decoration-unstable-v1.xml )
for n in "${!CP[@]}"; do b=$(basename "${CP[$n]}" .xml)
  "$SC" private-code "${CP[$n]}" "$G/$b-protocol.c"; "$SC" server-header "${CP[$n]}" "$G/$b-protocol.h"; done
declare -A XP=( [Wayland]=$WL/protocol/wayland.xml [XdgShell]=${CP[xdg-shell]} [PresentationTime]=${CP[presentation-time]}
  [Viewporter]=${CP[viewporter]} [XdgActivationV1]=${CP[xdg-activation-v1]} [XdgToplevelDragV1]=${CP[xdg-toplevel-drag-v1]}
  [TextInputUnstableV3]=${CP[text-input-unstable-v3]}
  [CursorShapeV1]=${CP[cursor-shape-v1]} [FractionalScaleV1]=${CP[fractional-scale-v1]}
  [ExtIdleNotifyV1]=${CP[ext-idle-notify-v1]} [PointerConstraintsUnstableV1]=${CP[pointer-constraints-unstable-v1]}
  [RelativePointerUnstableV1]=${CP[relative-pointer-unstable-v1]}
  [XdgDecorationUnstableV1]=${CP[xdg-decoration-unstable-v1]}
  [ServerDecoration]=${CP[server-decoration]} )
for n in "${!XP[@]}"; do "$SC" private-code-cpp "${XP[$n]}" "$G/$n.cpp"; "$SC" server-header-cpp "${XP[$n]}" "$G/$n.h"; done
SRCS=$(sed -n "/shared_library('wayland-server-inproc'/,/wl_files/p" meson.build | grep -o "'[A-Za-z]*\.cpp'" | tr -d "'")
# Private Haiku headers (headers/private/{shared,interface,system}). In order:
# HAIKU_PRIVATE_HEADERS, $HAIKU_SOURCE/headers/private, or the
# private headers installed in the sysroot by the haiku_devel package.
HDR=${HAIKU_PRIVATE_HEADERS:-}
if [ -z "$HDR" ]; then
  for c in ${HAIKU_SOURCE:+"$HAIKU_SOURCE/headers/private"} "$SR/boot/system/develop/headers/private"; do
    [ -d "$c/shared" ] && { HDR=$c; break; }
  done
fi
[ -n "$HDR" ] || { echo "private Haiku headers not found; set HAIKU_SOURCE or HAIKU_PRIVATE_HEADERS" >&2; exit 1; }
echo "private Haiku headers: $HDR"
OBJS=()
for s in $SRCS; do "$P/tools/hclang++" -std=c++20 -O2 -g0 -fPIC -fvisibility=hidden -Wall -Wno-unused-parameter -Wno-incompatible-function-pointer-types -Wno-incompatible-pointer-types -Wno-macro-redefined -Wno-visibility -Wno-unused-variable \
   -I"$G" -I"$W/src" -I"$HDR/shared" -I"$HDR/interface" -I"$HDR/system" -I"$HDR/system/arch/x86_64" \
   -c "$s" -o "$G/${s%.cpp}.o" & OBJS+=("$G/${s%.cpp}.o"); done; wait
for f in "$G"/*.cpp; do "$P/tools/hclang++" -std=c++20 -O2 -g0 -fPIC -fvisibility=hidden -w -I"$G" -I"$W/src" -c "$f" -o "${f%.cpp}.o" & OBJS+=("${f%.cpp}.o"); done
for f in "$G"/*-protocol.c; do "$CLANG" --target=x86_64-unknown-haiku --sysroot="$SR" -O2 -fPIC -w -I"$G" -c "$f" -o "${f%.c}.o" & OBJS+=("${f%.c}.o"); done
wait
# shellcheck disable=SC2016 # $ORIGIN is expanded by the loader
"$P/tools/hclang++" -shared -fPIC -Wl,-soname,libchromium_wayland_server_inproc.so '-Wl,-rpath=$ORIGIN' \
  -o "$O/lib/libchromium_wayland_server_inproc.so" "${OBJS[@]}" \
  -L"$O/dev-lib" -lbe -ltranslation -lgame -lchromium_wayland_server

mkdir -p "$O/licenses"; cp -f "$H"/licenses/* "$O/licenses/"
echo "built Wayland private stack in $O/lib/:"
ls -lh "$O/lib/"
if [ "${1:-}" = "--deploy" ]; then
  ssh -n "$HAIKU_SSH_HOST" 'rm -rf /boot/home/chr/lib.new && mkdir -p /boot/home/chr/lib.new /boot/home/chr/licenses/wayland-server'
  scp -q "$O"/lib/* "$HAIKU_SSH_HOST":/boot/home/chr/lib.new/
  ssh -n "$HAIKU_SSH_HOST" 'cd /boot/home/chr && { [ ! -e lib/libchromium_haiku_native.so ] || mv lib/libchromium_haiku_native.so lib.new/; } \
    && rm -rf lib && mv lib.new lib && rm -rf wayland-server-inproc.so licenses/x512-server'
  scp -q "$O"/licenses/* "$HAIKU_SSH_HOST":/boot/home/chr/licenses/wayland-server/
  echo "deployed to $HAIKU_SSH_HOST:/boot/home/chr/lib/ (private copy): $(find "$O/lib" -maxdepth 1 -mindepth 1 -printf '%f ')"
fi
