# shellcheck shell=bash
# Paths of the Chromium port, all derived from where this repository sits (<workspace>/haiku-port,
# by default <workspace> is <projects>/chromium). Scripts set HAIKU_PORT from their own location and
# source this file:
#   HAIKU_PORT=$(cd "$(dirname "$(readlink -f "$0")")/<up to the repo root>" && pwd); . "$HAIKU_PORT/paths.sh"
# Moving the project folder needs no edits. Every path can be overridden from the environment:
#   WORKSPACE       directory that holds the Chromium checkout, depot_tools, the sysroot and refs
#   CHROMIUM_SRC    Chromium source tree (default $WORKSPACE/chromium158/src)
#   DEPOT_TOOLS     depot_tools checkout (default $WORKSPACE/depot_tools)
#   SYSROOT_BASE    Haiku sysroots, one directory per hrev plus "current" (default $WORKSPACE/sysroot)
#   HAIKU_SYSROOT   sysroot used for the build (default $SYSROOT_BASE/current)
#   HAIKU_REFS      clones of X547/wayland and X547/wayland-server (default $WORKSPACE/refs)
#   WAYLAND_BUILD   scratch directory of the bundled Wayland build (default $WORKSPACE/wayland-server-build)
#   HAIKU_SSH_HOST  SSH target of the Haiku system, user@host or a Host from ~/.ssh/config (default: haiku)
#   HAIKU_SOURCE    Haiku source tree: private headers for the Wayland server, host tools and licence
#                   texts for the package (optional; see README.md)
#   HAIKU_TOOLS     directory with the Haiku host tools package, rc, xres, resattr and addattr
#   HAIKU_LICENSES  directory with the Haiku licence texts (default $HAIKU_SOURCE/data/system/data/licenses)
#   HAIKU_PRIVATE_HEADERS  private Haiku headers for the Wayland server (default: HAIKU_SOURCE, then the sysroot)
# Optional machine-specific settings. Git ignores paths.local.sh. To let the environment take
# precedence, assign defaults there with: : "${HAIKU_SOURCE:=/path/to/haiku}"
if [ -f "$HAIKU_PORT/paths.local.sh" ]; then
  # shellcheck source=/dev/null
  . "$HAIKU_PORT/paths.local.sh"
fi

WORKSPACE=${WORKSPACE:-$(dirname "$HAIKU_PORT")}
CHROMIUM158=${CHROMIUM158:-$WORKSPACE/chromium158}
CHROMIUM_SRC=${CHROMIUM_SRC:-$CHROMIUM158/src}
DEPOT_TOOLS=${DEPOT_TOOLS:-$WORKSPACE/depot_tools}
SYSROOT_BASE=${SYSROOT_BASE:-$WORKSPACE/sysroot}
HAIKU_SYSROOT=${HAIKU_SYSROOT:-$SYSROOT_BASE/current}
WAYLAND_BUILD=${WAYLAND_BUILD:-$WORKSPACE/wayland-server-build}
HAIKU_REFS=${HAIKU_REFS:-$WORKSPACE/refs}
# shellcheck disable=SC2034 # used by wayland-server/build-wayland-server.sh
REFS=$HAIKU_REFS
HAIKU_SOURCE=${HAIKU_SOURCE:-}
# GUEST is still accepted as an alias when HAIKU_SSH_HOST is unset.
HAIKU_SSH_HOST=${HAIKU_SSH_HOST:-${GUEST:-haiku}}
