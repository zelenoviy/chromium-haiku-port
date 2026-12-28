#!/bin/bash
# check-elf.sh BINARY...: checks a Haiku ELF before it goes to the guest.
# runtime_loader has no static-TLS (TPOFF) relocations and executables are ET_DYN.
# Env: CHROMIUM_SRC selects the toolchain. READELF overrides llvm-readelf.
HAIKU_PORT=$(cd "$(dirname "$(readlink -f "$0")")/.." && pwd); . "$HAIKU_PORT/paths.sh"
set -euo pipefail
B=$CHROMIUM_SRC/third_party/llvm-build/Release+Asserts/bin
RE=${READELF:-$B/llvm-readelf}
rc=0
for f in "$@"; do
  echo "== $f ($(du -h "$f" | cut -f1), stripped size $("$B/llvm-strip" -o /dev/stdout "$f" 2>/dev/null | wc -c | numfmt --to=iec 2>/dev/null || echo ?))"
  "$RE" -h "$f" | grep -E 'Type:' | sed 's/^ */  /'
  t=$("$RE" -r "$f" | grep -c 'TPOFF' || true); echo "  TPOFF relocations: $t"; [ "$t" = 0 ] || rc=1
  x=$("$RE" -d "$f" | grep -c 'TEXTREL' || true); echo "  TEXTREL: $x"; [ "$x" = 0 ] || rc=1
  echo "  NEEDED: $("$RE" -d "$f" | sed -n 's/.*Shared library: \[\(.*\)\]/\1/p' | tr '\n' ' ')"
  "$RE" -lW "$f" | grep -E '^\s+TLS' | sed 's/^ */  TLS segment: /' || echo "  TLS segment: none"
done
exit $rc
