#!/bin/bash
# build-chrome.sh [targets] : autoninja (siso) in out/haiku-chrome (stage 6, minimal chrome on Ozone-Wayland).
# Run through ~/tools/build.sh --notify. -k 0 so one round shows every compile error. Default target: chrome.
HAIKU_PORT=$(cd "$(dirname "$(readlink -f "$0")")/.." && pwd); . "$HAIKU_PORT/paths.sh"
set -euo pipefail
export PATH=$DEPOT_TOOLS:$PATH
cd ${CR:-$CHROMIUM158/src}
exec autoninja -C out/haiku-chrome -k 0 ${@:-chrome}
