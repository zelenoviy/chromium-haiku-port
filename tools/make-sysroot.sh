#!/bin/bash
# Build a Haiku sysroot from a running Haiku system over SSH (HAIKU_SSH_HOST, see paths.sh).
# Layout: <sysroot>/boot/system/... (mirrors the guest, which is what clang's Haiku driver expects:
#   --sysroot=S  =>  S/boot/system/develop/headers/..., -L S/boot/system/lib, -L S/boot/system/develop/lib)
# Env: BASE (sysroot directory, default $SYSROOT_BASE), MANIFEST (default tools/sysroot-packages.txt),
#      PKGDIR (downloaded packages, default $BASE/pkgs), REPO (HaikuPorts package mirror).
# Result: $SYSROOT_BASE/hrevNNNNN/ and symlink $SYSROOT_BASE/current -> hrevNNNNN. Rerunnable.
HAIKU_PORT=$(cd "$(dirname "$(readlink -f "$0")")/.." && pwd); . "$HAIKU_PORT/paths.sh"
set -euo pipefail
rmr() { [ -e "$1" ] && chmod -R u+w "$1"; rm -rf "$1"; }   # guest files are read-only
GUEST=$HAIKU_SSH_HOST
BASE=${BASE:-$SYSROOT_BASE}

hrev=$(ssh -n "$GUEST" 'uname -v' | grep -o 'hrev[0-9]*' | head -1)
[ -n "$hrev" ] || { echo "cannot determine the Haiku revision on SSH host '$GUEST'; set HAIKU_SSH_HOST (see README.md)" >&2; exit 1; }
# gcc support dir used by the guest's gcc (crtbegin*.o, libgcc*.a, libstdc++ headers, ...)
gccdir=$(ssh -n "$GUEST" 'realpath "$(dirname "$(gcc -print-libgcc-file-name)")"')
case "$gccdir" in /boot/system/*) ;; *) echo "unexpected gcc dir: $gccdir" >&2; exit 1;; esac
echo "guest $hrev, gcc support dir $gccdir"

dest="$BASE/$hrev"
tmp="$BASE/.tmp-$hrev"
rmr "$tmp"; mkdir -p "$tmp"

paths=(boot/system/develop/headers boot/system/develop/lib boot/system/lib "${gccdir#/}")
# optional extras if present in the guest
for p in boot/system/data/wayland-protocols boot/system/non-packaged/develop boot/system/non-packaged/lib boot/system/develop/tools/x86_64-unknown-haiku/lib; do
  ssh -n "$GUEST" "test -e /$p" && paths+=("$p") || true
done
# guest-native compiler executables are useless on the host; skip them
excl=(--exclude=cc1 --exclude=cc1plus --exclude=cc1obj --exclude=lto1 --exclude=lto-wrapper
      --exclude=collect2 --exclude=g++-mapper-server --exclude=plugin --exclude=install-tools)

ssh -n "$GUEST" "tar -C / ${excl[*]} -cf - ${paths[*]}" | tar -C "$tmp" -xf -
chmod -R u+w "$tmp"

# Pinned HaikuPorts packages (sysroot-packages.txt): runtime ones must match the guest, devel ones are
# downloaded, hash-checked, extracted in the guest (needs Haiku's `package` tool) and copied in.
MANIFEST=${MANIFEST:-$(dirname "$(realpath "$0")")/sysroot-packages.txt}
PKGDIR=${PKGDIR:-$BASE/pkgs}
REPO=${REPO:-https://eu.hpkg.haiku-os.org/haikuports/master/x86_64/current/packages}
mkdir -p "$PKGDIR"
: > "$tmp/PACKAGES"
while read -r kind file sum; do
  case "$kind" in ''|\#*) continue;; esac
  case "$kind" in
    runtime)
      got=$(ssh -n "$GUEST" "sha256sum /boot/system/packages/$file" | cut -d' ' -f1)
      [ "$got" = "$sum" ] || { echo "guest $file: sha256 $got, manifest wants $sum" >&2; exit 1; } ;;
    devel)
      if [ ! -f "$PKGDIR/$file" ]; then
        curl -fsSLo "$PKGDIR/$file.part" "$REPO/$file"; mv "$PKGDIR/$file.part" "$PKGDIR/$file"
      fi
      echo "$sum  $PKGDIR/$file" | sha256sum -c --quiet - || { echo "$file: bad sha256" >&2; exit 1; }
      scp -q "$PKGDIR/$file" "$GUEST:/tmp/$file" < /dev/null
      ssh -n "$GUEST" "rm -rf /tmp/sysroot-x && mkdir /tmp/sysroot-x && package extract -C /tmp/sysroot-x /tmp/$file && \
        tar -C /tmp/sysroot-x -cf - --exclude=./documentation --exclude=./.PackageInfo . && rm -rf /tmp/sysroot-x /tmp/$file" \
        | tar -C "$tmp/boot/system" -xf - ;;
    *) echo "manifest: unknown kind $kind" >&2; exit 1 ;;
  esac
  echo "$kind $file $sum" >> "$tmp/PACKAGES"
done < "$MANIFEST"
chmod -R u+w "$tmp"

# Haiku packagefs: some symlinks point at /packages/<pkg>/.self/<rest>, which equals /boot/system/<rest>.
# Rewrite them as relative links inside the sysroot so they resolve on the host.
while IFS= read -r l; do
  t=$(readlink "$l"); rest=${t#/packages/*/.self/}
  [ "$rest" != "$t" ] || continue
  rel=$(realpath -m --relative-to="$(dirname "$l")" "$tmp/boot/system/$rest")
  ln -sfn "$rel" "$l"
done < <(find "$tmp" -type l -lname '/packages/*')
rmr "$dest"; mv "$tmp" "$dest"
ln -sfn "$hrev" "$BASE/current"
echo "$gccdir" > "$dest/GCC_DIR"          # e.g. /boot/system/develop/tools/lib/gcc/x86_64-unknown-haiku/13.3.0
echo "$hrev"   > "$dest/HREV"
echo "sysroot: $dest ($(du -sh "$dest" | cut -f1)); current -> $(readlink "$BASE/current")"
echo "absolute symlinks (should be none/explainable):"; find "$dest" -type l -lname '/*' | head
echo "broken symlinks: $(find "$dest" -xtype l | wc -l)"

# Wayland stack (stage 5.1): the sysroot must carry what Ozone-Wayland and the test client link against.
for f in boot/system/develop/headers/wayland-client.h boot/system/develop/headers/xkbcommon/xkbcommon.h \
         boot/system/develop/lib/pkgconfig/wayland-client.pc boot/system/develop/lib/pkgconfig/xkbcommon.pc \
         boot/system/develop/lib/pkgconfig/libffi.pc boot/system/lib/libwayland-client.so.0 \
         boot/system/lib/libxkbcommon.so.0 boot/system/lib/wayland-server-inproc.so \
         boot/system/data/wayland-protocols/stable/xdg-shell/xdg-shell.xml; do
  [ -e "$dest/$f" ] || { echo "sysroot: missing $f (Wayland packages from sysroot-packages.txt not installed in the guest?)" >&2; exit 1; }
done
echo "wayland files present; pkg-config: $(dirname "$(realpath "$0")")/haiku-pkg-config --modversion wayland-client xkbcommon"
