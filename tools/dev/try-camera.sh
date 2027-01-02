#!/usr/bin/env bash
# The manual check of the PC's real webcam, that no automatic test may open: to be run by its owner.
#
#   AA_INPUTS=C:/aosp tools/dev/try-camera.sh [front|back]        (Git Bash or MSYS2, from the repository)
#
# Opens samples/camera-demo in a window, on Windows' first camera (Media Foundation), said to be in front of the screen
# (front, the default: a mirrored preview, as on a phone) or behind it (back). Choose "While using the app": the webcam's
# light turns on and the preview shows at the top; a click on it takes a photograph, shown at the bottom on its side, as the
# sensor of a phone gives it. Things to try: minimise nothing but go to another application of the window (the light turns
# off within five seconds), unplug the webcam ("caméra perdue"), open it in another program first, refuse the camera to
# desktop applications (Settings > Privacy & security > Camera). Close the window: the light is off.
# No picture is written anywhere; the data of the run is removed at the end. Nothing is changed in Windows' settings.
#
# Environment: AA_BUILD (build directory, default build), AA_INPUTS (output of tools/fetch-android-inputs.sh).
set -euo pipefail
case ${1:-front} in
  front|back) facing=${1:-front} ;;
  *) echo "usage: $0 [front|back]" >&2; exit 2 ;;
esac
build=$(cygpath -m "$(realpath "${AA_BUILD:-build}")")
inputs=$(cygpath -m "${AA_INPUTS:?AA_INPUTS: dossier produit par tools/fetch-android-inputs.sh}")
data=$(mktemp -d)
trap 'rm -rf "$data"' EXIT
AA_HOST_MICROPHONE=none AA_HOST_SENSORS=none AA_HOST_VOICES=none AA_HOST_PRINTERS=none AA_HOST_RECOGNIZERS=none AA_HOST_HELLO=none AA_HOST_LOCATION=none AA_HOST_CAMERA="webcam $facing" "$build/apps/cli/anyandroid.exe" exec --window \
  --bootclasspath "$inputs/libcore17" --system-image "$inputs/aosp17/system.img" \
  --host-dex "$build/apps/cli/anyandroid-host.dex" --data-dir "$(cygpath -m "$data")" \
  "$build/samples/camera-demo.apk" aa.host.ProcessLauncher com.anyandroid.samples.camera
