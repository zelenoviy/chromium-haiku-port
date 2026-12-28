#!/bin/bash
# deploy-chrome.sh : strip out/haiku-chrome/chrome, copy it to the WSL guest /boot/home/chr, attach the application
# resources (native-shim/app.rdef: signature application/x-vnd.Chromium, multi-launch, version) with rc + xres,
# register it with mimeset, and build/copy libchromium_haiku_native.so into lib/ next to it (stage 6.2a). Paks and other
# files are not touched (copy them by hand when resources change). Stops a running guest chrome first. Rerunnable.
HAIKU_PORT=$(cd "$(dirname "$(readlink -f "$0")")/.." && pwd); . "$HAIKU_PORT/paths.sh"
set -euo pipefail
S=$CHROMIUM158/src; P=$HAIKU_PORT; T=$(mktemp)
trap 'rm -f "$T"' EXIT
$S/third_party/llvm-build/Release+Asserts/bin/llvm-strip -o "$T" $S/out/haiku-chrome/chrome
scp -q "$P/tests/native-shim/guest/"*.sh "$HAIKU_SSH_HOST":/boot/home/np/ 2>/dev/null || { ssh -n "$HAIKU_SSH_HOST" 'mkdir -p /boot/home/np'; scp -q "$P/tests/native-shim/guest/"*.sh "$HAIKU_SSH_HOST":/boot/home/np/; }
ssh -n "$HAIKU_SSH_HOST" 'sh /boot/home/np/chr-stop.sh'
scp -q "$T" "$HAIKU_SSH_HOST":/boot/home/chr/chrome.new
scp -q "$P/native-shim/app.rdef" "$HAIKU_SSH_HOST":/boot/home/chr/app.rdef
scp -q "$P/packaging/fonts.conf" "$HAIKU_SSH_HOST":/boot/home/chr/fonts.conf
ssh -n "$HAIKU_SSH_HOST" 'set -e; cd /boot/home/chr && chmod +x chrome.new && rc -o app.rsrc app.rdef && xres -o chrome.new app.rsrc \
  && mv -f chrome.new chrome && mimeset -f chrome && catattr BEOS:APP_SIG chrome | tail -1'
"$P/native-shim/build-shim.sh" --deploy
echo "deployed chrome md5 $(md5sum "$T" | cut -c1-8)"
