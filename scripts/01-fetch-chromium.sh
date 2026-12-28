#!/bin/bash
# 01-fetch-chromium.sh [--help]
# Step 1 of the build: get depot_tools and a Chromium checkout at the pinned base revision.
#   - checks the host tools (git, python3, curl, tar, xz)
#   - clones depot_tools into $DEPOT_TOOLS if it is missing
#   - fetches Chromium into $WORKSPACE/chromium158 (gclient) if $CHROMIUM_SRC is missing
#   - checks out Chromium 159.0.8154.115 (commit e5982cbe73ad11a203eb68b4c9ca5147251f7056,
#     tag haiku-base-159) and syncs the dependencies (gclient sync --nohooks, then runhooks)
# An existing checkout is reused; the script stops if it has uncommitted changes to tracked files.
# Paths come from paths.sh and can be overridden (WORKSPACE, CHROMIUM_SRC, DEPOT_TOOLS).
set -euo pipefail
HAIKU_PORT=$(cd "$(dirname "$(readlink -f "$0")")/.." && pwd); . "$HAIKU_PORT/paths.sh"

BASE_COMMIT=e5982cbe73ad11a203eb68b4c9ca5147251f7056
BASE_VERSION=159.0.8154.115

case "${1:-}" in
  -h|--help) sed -n '2,12p' "$0" | sed 's/^# \{0,1\}//'; exit 0 ;;
  "") ;;
  *) echo "01-fetch-chromium.sh: unknown option: $1" >&2; exit 2 ;;
esac
die() { echo "01-fetch-chromium.sh: $*" >&2; exit 1; }

missing=()
for t in git python3 curl tar xz; do command -v "$t" >/dev/null 2>&1 || missing+=("$t"); done
[ ${#missing[@]} -eq 0 ] || die "missing host tools: ${missing[*]} (install them with your distribution's package manager)"
[ "$(uname -s)" = Linux ] && [ "$(uname -m)" = x86_64 ] || die "the build host must be Linux x86_64"

if [ ! -x "$DEPOT_TOOLS/gclient" ]; then
  echo "cloning depot_tools into $DEPOT_TOOLS"
  git clone https://chromium.googlesource.com/chromium/tools/depot_tools.git "$DEPOT_TOOLS"
fi
export PATH=$DEPOT_TOOLS:$PATH
export DEPOT_TOOLS_UPDATE=${DEPOT_TOOLS_UPDATE:-1}

if [ ! -e "$CHROMIUM_SRC/.git" ]; then
  checkout_dir=$(dirname "$CHROMIUM_SRC")
  [ "$(basename "$CHROMIUM_SRC")" = src ] || die "CHROMIUM_SRC must end in /src (gclient creates <dir>/src)"
  mkdir -p "$checkout_dir"
  cd "$checkout_dir"
  echo "fetching Chromium into $checkout_dir (this downloads tens of gigabytes)"
  fetch --nohooks chromium
fi

SRC=$CHROMIUM_SRC
[ -z "$(git -C "$SRC" status --porcelain --untracked-files=no --ignore-submodules=all)" ] \
  || die "$SRC has uncommitted changes to tracked files; commit, stash or revert them first"

if ! git -C "$SRC" cat-file -e "$BASE_COMMIT^{commit}" 2>/dev/null; then
  echo "fetching base commit $BASE_COMMIT"
  git -C "$SRC" fetch origin "$BASE_COMMIT" || git -C "$SRC" fetch --tags origin
fi
git -C "$SRC" cat-file -e "$BASE_COMMIT^{commit}" 2>/dev/null \
  || die "base commit $BASE_COMMIT ($BASE_VERSION) is not available in $SRC"

if [ "$(git -C "$SRC" rev-parse HEAD)" != "$BASE_COMMIT" ]; then
  echo "checking out $BASE_COMMIT ($BASE_VERSION)"
  git -C "$SRC" checkout -q --detach "$BASE_COMMIT"
fi
cd "$(dirname "$SRC")"
gclient sync --nohooks --revision "src@$BASE_COMMIT"
gclient runhooks

ver=$(sed -n 's/^\(MAJOR\|MINOR\|BUILD\|PATCH\)=\([0-9]*\)$/\2/p' "$SRC/chrome/VERSION" | paste -sd.)
[ "$ver" = "$BASE_VERSION" ] || die "chrome/VERSION is $ver, expected $BASE_VERSION"
echo "Chromium $ver at $BASE_COMMIT is ready in $SRC"
echo "next: scripts/02-apply-patches.sh"
