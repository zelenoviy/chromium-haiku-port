#!/bin/bash
# deploy-chrome.sh : strip out/haiku-chrome/chrome, copy it to /boot/home/chr on the Haiku system (HAIKU_SSH_HOST),
# attach the application resources (native-shim/app.rdef) with rc + xres, register it with mimeset, and build/copy
# libchromium_haiku_native.so into lib/ next to it. Paks and other files are not touched: for the first installation
# copy the portable folder from scripts/06-stage-portable.sh to /boot/home/chr, or install the package.
# The Haiku system needs OpenSSH and the Haiku commands rc, xres, mimeset and catattr.
# Stops a running Chromium in /boot/home/chr first. Rerunnable.
HAIKU_PORT=$(cd "$(dirname "$(readlink -f "$0")")/.." && pwd); . "$HAIKU_PORT/paths.sh"
set -euo pipefail
S=${CR:-$CHROMIUM_SRC}; P=$HAIKU_PORT
[ -f "$S/out/haiku-chrome/chrome" ] || { echo "missing $S/out/haiku-chrome/chrome; run scripts/05-build-chrome.sh" >&2; exit 1; }
T=$(mktemp)
trap 'rm -f "$T"' EXIT
"$S/third_party/llvm-build/Release+Asserts/bin/llvm-strip" -o "$T" "$S/out/haiku-chrome/chrome"
ssh "$HAIKU_SSH_HOST" sh -s <<'EOF'
set -eu
mkdir -p /boot/home/chr
teams() { ps | awk '$1 ~ /chr\/chrome$/ || $1 == "./chrome" {print $(NF-3)}'; }
for i in 1 2 3 4 5 6; do
  t=$(teams); [ -z "$t" ] && exit 0
  if [ "$i" -gt 2 ]; then
    for p in $t; do kill -9 "$p" 2>/dev/null || true; done
  else
    for p in $t; do kill "$p" 2>/dev/null || true; done
  fi
  sleep 2
done
EOF
scp -q "$T" "$HAIKU_SSH_HOST":/boot/home/chr/chrome.new
scp -q "$P/native-shim/app.rdef" "$HAIKU_SSH_HOST":/boot/home/chr/app.rdef
scp -q "$P/packaging/fonts.conf" "$HAIKU_SSH_HOST":/boot/home/chr/fonts.conf
ssh -n "$HAIKU_SSH_HOST" 'set -e; cd /boot/home/chr && chmod +x chrome.new && rc -o app.rsrc app.rdef && xres -o chrome.new app.rsrc \
  && mv -f chrome.new chrome && mimeset -f chrome && catattr BEOS:APP_SIG chrome | tail -1'
CR="$S" "$P/native-shim/build-shim.sh" --deploy
echo "deployed chrome md5 $(md5sum "$T" | cut -c1-8)"
