#!/bin/bash
# js.sh TARGET JS : run JS in a chrome DevTools target in the WSL Haiku guest (port 9223) through a short ssh tunnel.
set -euo pipefail
ssh -N -o ExitOnForwardFailure=yes -L 9333:127.0.0.1:9223 haiku & T=$!
trap 'kill $T 2>/dev/null' EXIT
for i in $(seq 1 20); do curl -s -o /dev/null http://127.0.0.1:9333/json/version && break; sleep 0.25; done
python3 "$(dirname "$0")/cdp.py" 9333 "$1" "$2"
