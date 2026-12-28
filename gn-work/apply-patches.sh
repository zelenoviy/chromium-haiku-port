#!/bin/bash
# apply-patches.sh [--check] [--force-base] [--help]
# Companion of gn-work/export-patches.sh: applies the patch series in patches/ to a Chromium tree.
#   patches/chromium/*.patch          -> $CHROMIUM_SRC
#   patches/<module>/*.patch          -> the matching sub-repository of $CHROMIUM_SRC (see MODULES)
# The series is based on Chromium 159.0.8154.115 (tag haiku-base-159,
# commit e5982cbe73ad11a203eb68b4c9ca5147251f7056); every repository must be checked out at the
# revision recorded in that commit.
#   --check       only verify that every series applies cleanly (git apply --check on a temporary
#                 index); nothing in the tree or the real index is modified
#   --force-base  apply even if a repository is not at its base revision (prints a warning)
# Patches are applied with git am --3way, so each patch becomes a commit. Rerunnable only on a
# tree that is still at the base revision; a repository that already carries the series is refused.
set -euo pipefail
HAIKU_PORT=$(cd "$(dirname "$(readlink -f "$0")")/.." && pwd); . "$HAIKU_PORT/paths.sh"

BASE_COMMIT=e5982cbe73ad11a203eb68b4c9ca5147251f7056
BASE_VERSION=159.0.8154.115
SRC=${CHROMIUM_SRC}
P=$HAIKU_PORT/patches

# sub-repository path -> patch directory (same mapping as export-patches.sh)
MODULES=(v8 third_party/angle third_party/dawn third_party/farmhash/src third_party/ffmpeg
  third_party/libc++/src third_party/libjpeg_turbo third_party/pdfium third_party/perfetto
  third_party/pthreadpool/src net/third_party/quiche/src third_party/swiftshader
  third_party/vulkan-loader/src third_party/webrtc)
declare -A DIR=([v8]=v8 [third_party/angle]=angle [third_party/dawn]=dawn [third_party/farmhash/src]=farmhash
  [third_party/ffmpeg]=ffmpeg [third_party/libc++/src]=libc++ [third_party/libjpeg_turbo]=libjpeg_turbo
  [third_party/pdfium]=pdfium [third_party/perfetto]=perfetto [third_party/pthreadpool/src]=pthreadpool
  [net/third_party/quiche/src]=quiche [third_party/swiftshader]=swiftshader
  [third_party/vulkan-loader/src]=vulkan-loader [third_party/webrtc]=webrtc)

usage() { sed -n '2,15p' "$0" | sed 's/^# \{0,1\}//'; }
check=0; force=0
for a in "$@"; do
  case "$a" in
    --check) check=1 ;;
    --force-base) force=1 ;;
    -h|--help) usage; exit 0 ;;
    *) echo "apply-patches.sh: unknown option: $a" >&2; usage >&2; exit 2 ;;
  esac
done

die() { echo "apply-patches.sh: $*" >&2; exit 1; }

[ -d "$SRC" ] || die "Chromium source tree not found: $SRC (set CHROMIUM_SRC or WORKSPACE)"
git -C "$SRC" rev-parse --git-dir >/dev/null 2>&1 || die "$SRC is not a git checkout"
git -C "$SRC" cat-file -e "HEAD:chrome/VERSION" 2>/dev/null || die "$SRC has no chrome/VERSION; is this a Chromium tree?"
ver=$(git -C "$SRC" show HEAD:chrome/VERSION | sed -n 's/^\(MAJOR\|MINOR\|BUILD\|PATCH\)=\([0-9]*\)$/\2/p' | paste -sd.)
[ "$ver" = "$BASE_VERSION" ] || echo "apply-patches.sh: warning: chrome/VERSION is $ver, the series is based on $BASE_VERSION" >&2
git -C "$SRC" cat-file -e "$BASE_COMMIT^{commit}" 2>/dev/null \
  || die "base commit $BASE_COMMIT (haiku-base-159, $BASE_VERSION) is not in $SRC; fetch the full history or that commit"

# repo_state <dir>: prints "clean" or a reason; also refuses an unfinished git am
repo_problem() {
  local d=$1 g
  [ -e "$d/.git" ] || { echo "not a git repository"; return; }
  g=$(git -C "$d" rev-parse --git-dir); case "$g" in /*) ;; *) g=$d/$g ;; esac
  [ -d "$g/rebase-apply" ] || [ -d "$g/rebase-merge" ] && { echo "a previous git am/rebase is still in progress (git am --abort?)"; return; }
  [ -z "$(git -C "$d" status --porcelain --untracked-files=no)" ] || { echo "has uncommitted changes to tracked files"; return; }
  echo clean
}

# apply_series <label> <dir> <expected base> <patch dir>
apply_series() {
  local label=$1 d=$2 base=$3 pd=$4 head problem n idx
  shopt -s nullglob; local patches=("$pd"/*.patch); shopt -u nullglob
  n=${#patches[@]}
  [ "$n" -gt 0 ] || { echo "$label: no patches in $pd, skipped"; return 0; }
  [ -d "$d" ] || die "$label: directory missing: $d (run gclient sync first)"
  problem=$(repo_problem "$d")
  [ "$problem" = clean ] || die "$label: $d $problem"
  head=$(git -C "$d" rev-parse HEAD)
  if [ "$head" != "$base" ]; then
    if [ "$force" = 1 ]; then
      echo "$label: warning: HEAD $head is not the base revision $base (--force-base)" >&2
    else
      die "$label: $d is at $head, expected the base revision $base (already patched, or a different Chromium version?). Use --force-base to try anyway."
    fi
  fi
  if [ "$check" = 1 ]; then
    # Apply the series in order to a temporary index whose new blobs go to a temporary object
    # directory (the repository objects are only read through the alternates), so neither the
    # working tree, the real index nor the repository is modified.
    idx=$(mktemp "${TMPDIR:-/tmp}/apply-patches-index.XXXXXX"); rm -f "$idx"
    objs=$(mktemp -d "${TMPDIR:-/tmp}/apply-patches-objects.XXXXXX")
    gd=$(git -C "$d" rev-parse --git-common-dir); case "$gd" in /*) ;; *) gd=$d/$gd ;; esac
    ok=1
    if ! GIT_INDEX_FILE=$idx git -C "$d" read-tree HEAD; then ok=0; fi
    if [ $ok = 1 ]; then
      for p in "${patches[@]}"; do
        GIT_INDEX_FILE=$idx GIT_OBJECT_DIRECTORY=$objs GIT_ALTERNATE_OBJECT_DIRECTORIES="$gd/objects" \
          git -C "$d" apply --cached "$p" || { ok=0; break; }
      done
    fi
    rm -rf "$idx" "$objs"
    [ $ok = 1 ] || die "$label: patches do not apply cleanly to $d"
    echo "$label: $n patches apply cleanly"
  else
    if ! git -C "$d" am --3way -q "${patches[@]}"; then
      git -C "$d" am --abort >/dev/null 2>&1 || true
      die "$label: git am failed in $d (the series was rolled back)"
    fi
    echo "$label: $n patches applied, HEAD $(git -C "$d" rev-parse --short HEAD)"
  fi
}

apply_series chromium "$SRC" "$BASE_COMMIT" "$P/chromium"
for m in "${MODULES[@]}"; do
  pin=$(git -C "$SRC" ls-tree "$BASE_COMMIT" "$m" | awk '{print $3}')
  [ -n "$pin" ] || die "${DIR[$m]}: $BASE_COMMIT has no gitlink for $m"
  apply_series "${DIR[$m]}" "$SRC/$m" "$pin" "$P/${DIR[$m]}"
done
[ "$check" = 1 ] && echo "check finished: nothing was modified" || echo "all patches applied"
