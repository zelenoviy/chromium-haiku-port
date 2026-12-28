#!/bin/bash
# Make a Haiku guest carry exactly the packages pinned in sysroot-packages.txt (runtime rows).
# Usage: HAIKU_SSH_HOST=user@host tools/guest-install-pinned.sh [--check]
#   --check : only report (exit 1 if anything differs). Without it, missing packages are downloaded here,
#             hash-checked and copied to /boot/system/packages of the guest (packagefs activates them). Never removes anything.
# SSH: HAIKU_SSH_HOST is an ssh host; SSH_CMD overrides the ssh command (e.g. a jump through another host). Rerunnable.
# Env: SCP_CMD (default "scp -q"), MANIFEST (default tools/sysroot-packages.txt),
#      PKGDIR (default $SYSROOT_BASE/pkgs), REPO (HaikuPorts package mirror).
HAIKU_PORT=$(cd "$(dirname "$(readlink -f "$0")")/.." && pwd); . "$HAIKU_PORT/paths.sh"
set -euo pipefail
GUEST=$HAIKU_SSH_HOST
SSH=${SSH_CMD:-ssh -n}
SCP=${SCP_CMD:-scp -q}
MANIFEST=${MANIFEST:-$(dirname "$(realpath "$0")")/sysroot-packages.txt}
PKGDIR=${PKGDIR:-$SYSROOT_BASE/pkgs}
REPO=${REPO:-https://eu.hpkg.haiku-os.org/haikuports/master/x86_64/current/packages}
check_only=0; [ "${1:-}" = "--check" ] && check_only=1
mkdir -p "$PKGDIR"; bad=0
while read -r kind file sum; do
  case "$kind" in ''|\#*) continue;; esac
  [ "$kind" = runtime ] || continue
  got=$($SSH "$GUEST" "sha256sum /boot/system/packages/$file 2>/dev/null" </dev/null | cut -d' ' -f1 || true)
  if [ "$got" = "$sum" ]; then echo "ok       $file"; continue; fi
  if [ -n "$got" ]; then echo "MISMATCH $file (guest $got)" >&2; bad=1; continue; fi
  if [ $check_only = 1 ]; then echo "MISSING  $file"; bad=1; continue; fi
  [ -f "$PKGDIR/$file" ] || { curl -fsSLo "$PKGDIR/$file.part" "$REPO/$file"; mv "$PKGDIR/$file.part" "$PKGDIR/$file"; }
  echo "$sum  $PKGDIR/$file" | sha256sum -c --quiet - || { echo "$file: bad sha256 after download" >&2; exit 1; }
  $SCP "$PKGDIR/$file" "$GUEST:/boot/system/packages/$file.part" </dev/null
  $SSH "$GUEST" "mv /boot/system/packages/$file.part /boot/system/packages/$file"
  echo "installed $file"
done < "$MANIFEST"
exit $bad
