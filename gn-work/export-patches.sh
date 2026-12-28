#!/bin/bash
# export-patches.sh : export the series (branch haiku-port-159 of $CHROMIUM158/src and its submodules) to
# $HAIKU_PORT/patches/<module>/ and check patch-id parity. The 154 series is frozen in patches-154/. Rerunnable.
# Uses the branch refs, not HEAD: the src tree may be checked out on another branch (e.g. haiku-port-159-native).
HAIKU_PORT=$(cd "$(dirname "$(readlink -f "$0")")/.." && pwd); . "$HAIKU_PORT/paths.sh"
set -euo pipefail
NEW=$CHROMIUM158/src; P=$HAIKU_PORT/patches
declare -A MOD=([v8]=v8 [third_party/angle]=angle [third_party/dawn]=dawn [third_party/farmhash/src]=farmhash
  [third_party/ffmpeg]=ffmpeg [third_party/libc++/src]=libc++ [third_party/libc++abi/src]=libc++abi
  [third_party/pdfium]=pdfium [third_party/libjpeg_turbo]=libjpeg_turbo [third_party/perfetto]=perfetto [third_party/pthreadpool/src]=pthreadpool
  [third_party/webrtc]=webrtc [net/third_party/quiche/src]=quiche
  [third_party/swiftshader]=swiftshader [third_party/vulkan-loader/src]=vulkan-loader)
# Rewrites only the module dirs below; patches/haiku (kernel series) is not ours to touch here.
for d in "${MOD[@]}" chromium; do rm -rf "$P/$d"; done; mkdir -p "$P/chromium"
cd $NEW; git format-patch -q -o "$P/chromium" haiku-base-159..haiku-port-159
a=$(git log -p haiku-base-159..haiku-port-159 | git patch-id --stable | awk '{print $1}' | sort | md5sum)
b=$(cat "$P"/chromium/*.patch | git patch-id --stable | awk '{print $1}' | sort | md5sum)
[ "$a" = "$b" ] && echo "chromium: $(ls "$P/chromium" | wc -l) patches, patch-id parity OK" || { echo "chromium: PARITY MISMATCH"; exit 1; }
for p in "${!MOD[@]}"; do
  pin=$(git -C $NEW ls-tree haiku-base-159 "$p" | awk '{print $3}'); n=$(git -C "$NEW/$p" rev-list --count $pin..haiku-port-159)
  [ "$n" = 0 ] && { echo "${MOD[$p]}: 0 (upstream has it)"; continue; }
  mkdir -p "$P/${MOD[$p]}"; git -C "$NEW/$p" format-patch -q -o "$P/${MOD[$p]}" $pin..haiku-port-159
  [ "$(git -C $NEW ls-tree haiku-port-159 "$p" | awk '{print $3}')" = "$(git -C "$NEW/$p" rev-parse haiku-port-159)" ] || echo "${MOD[$p]}: WARNING gitlink != haiku-port-159"
  echo "${MOD[$p]}: $n"
done
