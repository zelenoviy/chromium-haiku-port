#!/bin/bash
# export-patches.sh : export the series (branch haiku-port-159 of $CHROMIUM_SRC and its submodules) to
# $HAIKU_PORT/patches/<module>/ and check patch-id parity. Rerunnable.
# Uses the branch refs: the src tree may be checked out on another branch. A repository without the
# haiku-port-159 branch is exported from its current HEAD (as after gn-work/apply-patches.sh).
# The base is the tag haiku-base-159, or the pinned Chromium 159.0.8154.115 commit if the tag is missing.
HAIKU_PORT=$(cd "$(dirname "$(readlink -f "$0")")/.." && pwd); . "$HAIKU_PORT/paths.sh"
set -euo pipefail
NEW=$CHROMIUM_SRC; P=$HAIKU_PORT/patches
declare -A MOD=([v8]=v8 [third_party/angle]=angle [third_party/dawn]=dawn [third_party/farmhash/src]=farmhash
  [third_party/ffmpeg]=ffmpeg [third_party/libc++/src]=libc++ [third_party/libc++abi/src]=libc++abi
  [third_party/pdfium]=pdfium [third_party/libjpeg_turbo]=libjpeg_turbo [third_party/perfetto]=perfetto [third_party/pthreadpool/src]=pthreadpool
  [third_party/webrtc]=webrtc [net/third_party/quiche/src]=quiche
  [third_party/swiftshader]=swiftshader [third_party/vulkan-loader/src]=vulkan-loader)
die() { echo "export-patches.sh: $*" >&2; exit 1; }
BASE=haiku-base-159
[ -d "$NEW" ] || die "Chromium source tree not found: $NEW (set CHROMIUM_SRC or WORKSPACE)"
if ! git -C "$NEW" rev-parse -q --verify "$BASE^{commit}" >/dev/null; then
  BASE=e5982cbe73ad11a203eb68b4c9ca5147251f7056
fi
git -C "$NEW" cat-file -e "$BASE^{commit}" 2>/dev/null || die "base commit $BASE is not in $NEW"

# Check every input before replacing any existing patches.
declare -A TIP=()
for p in . "${!MOD[@]}"; do
  d=$NEW; [ "$p" = . ] || d=$NEW/$p
  [ -e "$d/.git" ] || die "$d is not a git checkout; run gclient sync first"
  if git -C "$d" show-ref --verify --quiet refs/heads/haiku-port-159; then
    TIP[$p]=haiku-port-159
  else
    TIP[$p]=$(git -C "$d" rev-parse HEAD)
  fi
  if [ "$p" != . ]; then
    [ -n "$(git -C "$NEW" ls-tree "$BASE" "$p")" ] || die "$BASE has no gitlink for $p"
  fi
done

# Rewrites only the module dirs below; patches/haiku (kernel series) is not ours to touch here.
for d in "${MOD[@]}" chromium; do rm -rf "${P:?}/$d"; done; mkdir -p "$P/chromium"
cd "$NEW"; git format-patch -q -o "$P/chromium" "$BASE..${TIP[.]}"
a=$(git log -p "$BASE..${TIP[.]}" | git patch-id --stable | awk '{print $1}' | sort | md5sum)
b=$(cat "$P"/chromium/*.patch | git patch-id --stable | awk '{print $1}' | sort | md5sum)
if [ "$a" = "$b" ]; then
  echo "chromium: $(find "$P/chromium" -maxdepth 1 -name '*.patch' | wc -l) patches, patch-id parity OK"
else
  echo "chromium: PARITY MISMATCH"; exit 1
fi
for p in "${!MOD[@]}"; do
  pin=$(git -C "$NEW" ls-tree "$BASE" "$p" | awk '{print $3}')
  tip=${TIP[$p]}
  n=$(git -C "$NEW/$p" rev-list --count "$pin..$tip")
  [ "$n" = 0 ] && { echo "${MOD[$p]}: 0 (upstream has it)"; continue; }
  mkdir -p "$P/${MOD[$p]}"; git -C "$NEW/$p" format-patch -q -o "$P/${MOD[$p]}" "$pin..$tip"
  [ "$(git -C "$NEW" ls-tree "${TIP[.]}" "$p" | awk '{print $3}')" = "$(git -C "$NEW/$p" rev-parse "$tip")" ] || echo "${MOD[$p]}: WARNING gitlink != $tip"
  echo "${MOD[$p]}: $n"
done
