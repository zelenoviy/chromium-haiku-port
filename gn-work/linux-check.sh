#!/bin/bash
# Linux regression check for the Haiku GN changes (158 tree, out/linux-ref from gn-work/linux-ref-158.sh). Does not build anything.
HAIKU_PORT=$(cd "$(dirname "$(readlink -f "$0")")/.." && pwd); . "$HAIKU_PORT/paths.sh"
set -uo pipefail
export PATH=$DEPOT_TOOLS:$PATH
cd $CHROMIUM158/src
SNAP=$HAIKU_PORT/gn-work/default-ninja-before
rm -rf $SNAP; mkdir -p $SNAP
(cd out/linux-ref && find . -name '*.ninja' -print0 | cpio -0pdm --quiet $SNAP) 2>/dev/null || \
  (cd out/linux-ref && find . -name '*.ninja' | while read f; do mkdir -p $SNAP/$(dirname $f); cp -p $f $SNAP/$f; done)
echo "snapshot: $(find $SNAP -name '*.ninja' | wc -l) ninja files"
cp out/linux-ref/args.gn /tmp/args.gn.before
echo "== gn gen out/linux-ref"
gn gen out/linux-ref; echo "gn gen rc=$?"
cmp -s /tmp/args.gn.before out/linux-ref/args.gn && echo "args.gn unchanged"
echo "== diff of generated ninja files (excluding build.ninja.d / regeneration bits)"
diff -rq $SNAP out/linux-ref --exclude='*.o' --exclude='*.d' 2>/dev/null | grep '\.ninja' | grep -v 'Only in out/linux-ref: [^.]*$' | head -20
diff -r $SNAP/toolchain.ninja out/linux-ref/toolchain.ninja | head -20
echo "== dry run"
autoninja -C out/linux-ref -n content_shell 2>&1 | tail -15
