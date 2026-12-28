#!/bin/bash
# 03-build-sysroot.sh [--install-packages] [--help]
# Step 3 of the build: create the Haiku sysroot (headers and libraries of a Haiku x86_64 system)
# in $SYSROOT_BASE/hrevNNNNN, with $SYSROOT_BASE/current pointing to it.
# The sysroot is copied over SSH from a running Haiku x86_64 system (a real machine or a VM)
# by tools/make-sysroot.sh. Point it at that system with:
#   HAIKU_SSH_HOST=<ssh host>   SSH target of the Haiku system, user@host or an alias (default: haiku)
# The Haiku system needs sshd, gcc and the packages pinned in tools/sysroot-packages.txt
# (fontconfig, the Wayland stack, libxkbcommon, libffi, xkeyboard_config).
#   --install-packages   first install the pinned runtime packages on that system
#                        (tools/guest-install-pinned.sh)
# The pinned devel packages are downloaded from the HaikuPorts repository; a local mirror can be
# used with REPO=<url or directory URL>.
set -euo pipefail
HAIKU_PORT=$(cd "$(dirname "$(readlink -f "$0")")/.." && pwd); . "$HAIKU_PORT/paths.sh"

install=0
for a in "$@"; do
  case "$a" in
    --install-packages) install=1 ;;
    -h|--help) sed -n '2,14p' "$0" | sed 's/^# \{0,1\}//'; exit 0 ;;
    *) echo "03-build-sysroot.sh: unknown option: $a" >&2; exit 2 ;;
esac
done
die() { echo "03-build-sysroot.sh: $*" >&2; exit 1; }

GUEST=$HAIKU_SSH_HOST
export GUEST
guest_os=$(ssh -n -o BatchMode=yes "$GUEST" 'uname -s' 2>/dev/null || true)
[[ "$guest_os" == *Haiku* ]] \
  || die "cannot reach a Haiku system over SSH as '$GUEST'; set HAIKU_SSH_HOST to its ssh host and make sure key-based login works"

if [ $install = 1 ]; then
  "$HAIKU_PORT/tools/guest-install-pinned.sh"
fi
BASE=$SYSROOT_BASE "$HAIKU_PORT/tools/make-sysroot.sh"
[ -e "$SYSROOT_BASE/current/boot/system/develop/headers/os/kernel/OS.h" ] \
  || die "sysroot $SYSROOT_BASE/current looks incomplete"
echo "sysroot: $SYSROOT_BASE/current -> $(readlink "$SYSROOT_BASE/current")"
echo "next: scripts/04-build-native-shim.sh --with-wayland"
