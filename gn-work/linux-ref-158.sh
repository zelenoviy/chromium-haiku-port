#!/bin/bash
# linux-ref-158.sh : Linux x64 reference build and test runs for the 158 tree (replaces out/Default of the 154 tree).
# out/linux-ref in $CHROMIUM158/src, args = gn-work/args.gn.linux + build timestamp from "now" (net_unittests).
# Results: $HAIKU_PORT/results/linux-<target>-158-<ts>.{json,log}, v8: linux-v8u-158-<ts>/ (one suite per process).
# Env: STEP=build|run|all (default all), JOBS (launcher jobs, default 8). Rerunnable.
HAIKU_PORT=$(cd "$(dirname "$(readlink -f "$0")")/.." && pwd); . "$HAIKU_PORT/paths.sh"
set -uo pipefail
export PATH=$DEPOT_TOOLS:$PATH CCACHE_DIR=$HOME/.ccache CCACHE_MAXSIZE=50G CCACHE_SLOPPINESS=time_macros
CR=${CR:-$CHROMIUM158/src}; O=$CR/out/linux-ref; R=$HAIKU_PORT/results; TS=$(date +%Y%m%d-%H%M%S)
T="base_unittests crypto_unittests boringssl_crypto_tests boringssl_ssl_tests ipc_tests mojo_unittests net_unittests skia_unittests sql_unittests"
cd "$CR"
if [ "${STEP:-all}" != run ]; then
  mkdir -p $O
  { cat $HAIKU_PORT/gn-work/args.gn.linux; echo 'compute_build_timestamp = "//tools/haiku_stage3/build_timestamp_now.py"'; } > $O/args.gn
  gn gen $O || exit 1
  ninja -C $O -k 0 -j 24 $T v8_unittests content_shell || exit 1
fi
[ "${STEP:-all}" = build ] && exit 0
cd $O
for t in $T; do
  echo "== $t"; ./$t --test-launcher-jobs=${JOBS:-8} --test-launcher-summary-output=$R/linux-$t-158-$TS.json > $R/linux-$t-158-$TS.log 2>&1; echo "$t rc=$?"
done
echo "== v8_unittests (sharded)"; bash $HAIKU_PORT/tests/v8u/run-sharded.sh ./v8_unittests $R/linux-v8u-158-$TS 600 120
python3 $HAIKU_PORT/tests/v8u/summarize.py $R/linux-v8u-158-$TS | head -5
