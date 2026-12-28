#!/bin/bash
# build-chrome.sh [targets] : siso incremental build in out/haiku-chrome.
# Run through ~/tools/build.sh --notify (or use ~/tools/build.sh --notify chromium [targets...]).
# Never use plain ninja on out/haiku-chrome: it wipes Siso's build log and forces a full rebuild.
HAIKU_PORT=$(cd "$(dirname "$(readlink -f "$0")")/.." && pwd); . "$HAIKU_PORT/paths.sh"
set -euo pipefail
cd "${CR:-$CHROMIUM158/src}"
exec ./third_party/siso/cipd/siso ninja -C out/haiku-chrome --offline -k 0 "${@:-chrome}"
