#!/usr/bin/env bash
# The manual check of the PC's real sensors, that no automatic test may read: to be run by its owner.
#
#   AA_INPUTS=C:/aosp tools/dev/try-sensors.sh        (Git Bash or MSYS2, from the repository)
#
# Lists in the terminal what Windows' own sensors (Windows.Devices.Sensors) give an application, then what each one says
# for five seconds. Move the PC meanwhile: lying flat, the accelerometer says about 0, 0, 9.8; raised on its left side, its
# first value nears 9.8. Most desktop PCs have none: the list is then empty. Nothing is kept: the data of the run are removed.
#
# Environment: AA_BUILD (build directory, default build), AA_INPUTS (output of tools/fetch-android-inputs.sh).
set -euo pipefail
build=$(cygpath -m "$(realpath "${AA_BUILD:-build}")")
inputs=$(cygpath -m "${AA_INPUTS:?AA_INPUTS: dossier produit par tools/fetch-android-inputs.sh}")
data=$(mktemp -d)
trap 'rm -rf "$data"' EXIT
unset AA_HOST_SENSORS  # Windows' own
AA_HOST_MICROPHONE=none AA_HOST_LOCATION=none AA_HOST_CAMERA=none AA_HOST_VOICES=none AA_HOST_PRINTERS=none AA_HOST_RECOGNIZERS=none AA_HOST_HELLO=none "$build/apps/cli/anyandroid.exe" exec \
  --bootclasspath "$inputs/libcore17" --system-image "$inputs/aosp17/system.img" \
  --host-dex "$build/apps/cli/anyandroid-host.dex" --data-dir "$(cygpath -m "$data")" \
  "$build/samples/platform-demo.apk" aa.host.ProcessLauncher com.anyandroid.samples.platform --probe aa.host.SensorsProbe
