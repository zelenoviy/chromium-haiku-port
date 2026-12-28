#!/bin/bash
# pa-grep.sh REGEX : search all Chromium-on-Haiku/BSD prior art clones for REGEX (file names + content)
HAIKU_PORT=$(cd "$(dirname "$(readlink -f "$0")")/.." && pwd); . "$HAIKU_PORT/paths.sh"
set -euo pipefail
re=$1
S=$REFS
for d in renkuos-rchromium-x86_64/port renkuos-rchromium-arm64/port rchromium-renku/port qtwebengine-haiku/patches freebsd-ports/www/chromium/files; do
  echo "=== $d"
  grep -rnE --include='*' -e "$re" "$S/$d" 2>/dev/null | cut -c1-260 | head -${N:-25} || true
done
