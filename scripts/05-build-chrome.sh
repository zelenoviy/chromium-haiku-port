#!/bin/bash
# 05-build-chrome.sh [--jobs N] [--offline] [--target NAME] [--help]
# Step 5 of the build: generate out/haiku-chrome with gn-work/gen-chrome.sh and build chrome
# with siso ninja (autoninja).
#   --jobs N       run at most N compile jobs in parallel (default: chosen by siso)
#   --offline      pass --offline to siso (do not contact a remote execution service)
#   --target NAME  ninja target (default: chrome)
# Output: $CHROMIUM_SRC/out/haiku-chrome/chrome
set -euo pipefail
HAIKU_PORT=$(cd "$(dirname "$(readlink -f "$0")")/.." && pwd); . "$HAIKU_PORT/paths.sh"

jobs=; offline=0; target=chrome
while [ $# -gt 0 ]; do
  case "$1" in
    --jobs) [ $# -ge 2 ] || { echo "05-build-chrome.sh: --jobs needs a number" >&2; exit 2; }; jobs=$2; shift 2 ;;
    --jobs=*) jobs=${1#--jobs=}; shift ;;
    --offline) offline=1; shift ;;
    --target) [ $# -ge 2 ] || { echo "05-build-chrome.sh: --target needs a name" >&2; exit 2; }; target=$2; shift 2 ;;
    -h|--help) sed -n '2,9p' "$0" | sed 's/^# \{0,1\}//'; exit 0 ;;
    *) echo "05-build-chrome.sh: unknown option: $1" >&2; exit 2 ;;
  esac
done
die() { echo "05-build-chrome.sh: $*" >&2; exit 1; }
[ -z "$jobs" ] || [[ $jobs =~ ^[0-9]+$ ]] || die "--jobs must be a number"

[ -d "$HAIKU_SYSROOT/boot/system/develop/headers" ] || die "sysroot $HAIKU_SYSROOT is missing; run scripts/03-build-sysroot.sh"
export PATH=$DEPOT_TOOLS:$PATH
CR=$CHROMIUM_SRC "$HAIKU_PORT/gn-work/gen-chrome.sh"

args=(-C "$CHROMIUM_SRC/out/haiku-chrome")
[ -n "$jobs" ] && args+=(-j "$jobs")
[ $offline = 1 ] && args+=(--offline)
autoninja "${args[@]}" "$target"
echo "built $CHROMIUM_SRC/out/haiku-chrome/$target"
echo "next: scripts/06-stage-portable.sh or scripts/07-package-hpkg.sh"
