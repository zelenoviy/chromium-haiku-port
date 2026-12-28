#!/bin/bash
# 02-apply-patches.sh [--check] [--force-base] [--help]
# Step 2 of the build: apply the port's patch series (patches/) to the Chromium checkout
# $CHROMIUM_SRC and its sub-repositories (v8, angle, dawn, ffmpeg, libc++, ...).
# All options are passed to gn-work/apply-patches.sh:
#   --check       only verify that the patches apply cleanly, change nothing
#   --force-base  apply even if a repository is not at the pinned base revision
set -euo pipefail
HAIKU_PORT=$(cd "$(dirname "$(readlink -f "$0")")/.." && pwd); . "$HAIKU_PORT/paths.sh"

for a in "$@"; do
  case "$a" in
    -h|--help) sed -n '2,8p' "$0" | sed 's/^# \{0,1\}//'; exit 0 ;;
  esac
done

"$HAIKU_PORT/gn-work/apply-patches.sh" "$@"
if [ "${1:-}" != --check ]; then echo "next: scripts/03-build-sysroot.sh"; fi
