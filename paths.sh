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
WORKSPACE=${WORKSPACE:-$(dirname "$HAIKU_PORT")}
CHROMIUM_PROJECT=$WORKSPACE
PROJECTS=$(dirname "$CHROMIUM_PROJECT")
CHROMIUM158=${CHROMIUM158:-$WORKSPACE/chromium158}
CHROMIUM_SRC=${CHROMIUM_SRC:-$CHROMIUM158/src}
DEPOT_TOOLS=${DEPOT_TOOLS:-$WORKSPACE/depot_tools}
SYSROOT_BASE=${SYSROOT_BASE:-$WORKSPACE/sysroot}
HAIKU_SYSROOT=${HAIKU_SYSROOT:-$SYSROOT_BASE/current}
WAYLAND_BUILD=${WAYLAND_BUILD:-$WORKSPACE/wayland-server-build}
HAIKU_REFS=${HAIKU_REFS:-$WORKSPACE/refs}
REFS=$HAIKU_REFS
HAIKU_SOURCE=${HAIKU_SOURCE:-}
# Local defaults of the original development layout, used only when the directory exists.
HAIKU_CUSTOM=${HAIKU_CUSTOM:-$PROJECTS/haiku-os/custom}
FORK_SOURCES=${FORK_SOURCES:-$PROJECTS/haiku-forks/sources}
# GUEST is still accepted as an alias when HAIKU_SSH_HOST is unset.
HAIKU_SSH_HOST=${HAIKU_SSH_HOST:-${GUEST:-haiku}}
