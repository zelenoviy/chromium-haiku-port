#!/bin/bash
# js.sh TARGET JS : run JS in a Chromium DevTools target on the Haiku system (port 9223) through a short ssh tunnel.
# Start Chromium there with --remote-debugging-port=9223. HAIKU_SSH_HOST selects the Haiku system (see paths.sh).
HAIKU_PORT=$(cd "$(dirname "$(readlink -f "$0")")/../.." && pwd); . "$HAIKU_PORT/paths.sh"
set -euo pipefail
[ $# -eq 2 ] || { echo "usage: gn-work/cdp/js.sh TARGET JS" >&2; exit 2; }
ssh -N -o ExitOnForwardFailure=yes -L 9333:127.0.0.1:9223 "$HAIKU_SSH_HOST" & T=$!
trap 'kill $T 2>/dev/null || true' EXIT
ready=0
for _ in $(seq 1 20); do
  if curl -sf -o /dev/null http://127.0.0.1:9333/json/version; then ready=1; break; fi
  kill -0 "$T" 2>/dev/null || break
  sleep 0.25
done
[ "$ready" = 1 ] || { echo "cannot reach Chromium DevTools on $HAIKU_SSH_HOST:9223; check HAIKU_SSH_HOST and start Chromium with --remote-debugging-port=9223" >&2; exit 1; }
python3 "$HAIKU_PORT/gn-work/cdp/cdp.py" 9333 "$1" "$2"
