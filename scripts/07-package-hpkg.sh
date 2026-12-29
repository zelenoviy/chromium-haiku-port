#!/bin/bash
# 07-package-hpkg.sh [--out-dir DIR] [--suffix NAME] [--revision N] [--help]
# Step 6 of the build: create the Haiku package with packaging/make-hpkg.sh.
#   --out-dir DIR  Chromium build directory (default: $CHROMIUM_SRC/out/haiku-chrome)
#   --suffix NAME  optional package suffix, e.g. rc1 -> chromium-159.0.8154.115~rc1-1-x86_64.hpkg
#                  default: no suffix -> chromium-159.0.8154.115-1-x86_64.hpkg
#   --revision N   package revision (default: 1)
# Needs the Chromium build (Ninja target chrome, step 5), the native shim and the bundled Wayland libraries (step 4
# --with-wayland), and the Haiku host tools package, rc, xres and resattr plus the Haiku licence texts.
# Point to them with:
#   HAIKU_TOOLS=<dir>     directory with the host tools (package, rc, xres, resattr) built from Haiku sources
#   HAIKU_LICENSES=<dir>  Haiku source tree's data/system/data/licenses
#   HAIKU_SOURCE=<dir>    Haiku source tree with a generated output directory; used when the two above are unset
# Output: out/packaging/*.hpkg
set -euo pipefail
HAIKU_PORT=$(cd "$(dirname "$(readlink -f "$0")")/.." && pwd); . "$HAIKU_PORT/paths.sh"

out_dir=; suffix=; rev=1
while [ $# -gt 0 ]; do
  case "$1" in
    --out-dir) [ $# -ge 2 ] || { echo "07-package-hpkg.sh: --out-dir needs a directory" >&2; exit 2; }; out_dir=$2; shift 2 ;;
    --out-dir=*) out_dir=${1#--out-dir=}; shift ;;
    --suffix) [ $# -ge 2 ] || { echo "07-package-hpkg.sh: --suffix needs a name" >&2; exit 2; }; suffix=$2; shift 2 ;;
    --suffix=*) suffix=${1#--suffix=}; shift ;;
    --revision) [ $# -ge 2 ] || { echo "07-package-hpkg.sh: --revision needs a number" >&2; exit 2; }; rev=$2; shift 2 ;;
    --revision=*) rev=${1#--revision=}; shift ;;
    -h|--help) sed -n '2,15p' "$0" | sed 's/^# \{0,1\}//'; exit 0 ;;
    *) echo "07-package-hpkg.sh: unknown option: $1" >&2; exit 2 ;;
  esac
done

env_args=(CR="$CHROMIUM_SRC")
[ -n "$out_dir" ] && env_args+=(BUILD_DIR="$out_dir")
if [ -n "$suffix" ]; then
  env "${env_args[@]}" "$HAIKU_PORT/packaging/make-hpkg.sh" "$suffix" "$rev"
else
  env "${env_args[@]}" "$HAIKU_PORT/packaging/make-hpkg.sh" "$rev"
fi
