#!/bin/bash
# gen-chrome.sh [extra gn args] : gn gen out/haiku-chrome for stage 6 (minimal full chrome on Ozone-Wayland, ADR-0017).
# Stage-5 args (gen-wl.sh) plus the minimal-chrome ones (stage 6.1 first guess). Root //tools/haiku_stage6 (= //chrome).
# GN only, no ninja. Env: N = lines of error to show, LOG = log path. Rerunnable.
HAIKU_PORT=$(cd "$(dirname "$(readlink -f "$0")")/.." && pwd); . "$HAIKU_PORT/paths.sh"
set -euo pipefail
export PATH=$DEPOT_TOOLS:$PATH
CR=${CR:-$CHROMIUM158/src}
# WHOLE=1: no root switches (whole-tree load, deferred row "Whole-tree GN load"); OUT=name of the out dir.
if [ "${WHOLE:-0}" = 1 ]; then export ROOT_TARGET= ROOT_PATTERN=; else export ROOT_TARGET=//tools/haiku_stage6 ROOT_PATTERN=//tools/haiku_stage6:*; fi  # :* also writes haiku_stage6_tests (6.2a)
OUTNAME=${OUT:-haiku-chrome}
LOG=${LOG:-/tmp/gen-chrome.log}
ARGS=(
  'angle_enable_gl = false' 'angle_enable_vulkan = false' 'angle_enable_null = true' 'angle_enable_wgpu = false'
  'angle_shared_libvulkan = false'
  'dawn_use_swiftshader = false' 'dawn_enable_vulkan = false' 'enable_swiftshader_vulkan = false'
  # Host Blink snapshot generator needs the Linux defaults for dbus/glib/gtk.
  # Haiku target defaults already keep those off (is_linux is false).
  'use_v8_context_snapshot = true'
  'ozone_platform_wayland = true' 'use_system_libwayland = true' 'use_wayland_gbm = false' 'use_xkbcommon = true'
  "haiku_pkg_config = \"$HAIKU_PORT/tools/haiku-pkg-config\""
  # --- stage 6.1 minimal chrome: every line here is a deferred.md row ---
  'enable_printing = true' 'enable_print_preview = false' 'enable_pdf = true' 'use_cups = false'
  'enable_widevine = false'
  'use_kerberos = false'
  # stage 6.1: side-effect features off where GN allows (deferred.md "Features switched off for minimal chrome")
  'enterprise_local_content_analysis = false'
  # 6.1 round 1: enterprise_watermark is on (is_haiku in its default; data_protection_ui_controller needs its mojom)
  # message center: Chrome's own notification popups until native BNotification (6.2); arg so content_shell is unchanged
  'enable_message_center = true'
  'enable_bound_session_credentials = false' 'enable_hangout_services_extension = false'
  'enable_service_discovery = false' 'enable_mdns = false' 'enable_vr = false' 'enable_paint_preview = false'
  'enable_background_mode = false'
  # ML/AI services, same list as gen-wl.sh (keeps the content_shell graph small)
  'use_on_device_model_service = false'  # screen AI, on-device translation: forced by GN (deferred.md)
  'webnn_use_tflite = false' 'webnn_use_litert = false'
)
[ -d "$CR/v8/tools/metagen" ] && ARGS+=('v8_use_metagen = false')
cd "$CR"
if ! $HAIKU_PORT/gn-work/gen-haiku.sh "$OUTNAME" "${ARGS[@]}" "$@" > "$LOG" 2>&1; then
  sed -n '/^ERROR/,$p' "$LOG" | head -"${N:-40}"; exit 1
fi
grep -E '^Done' "$LOG"
