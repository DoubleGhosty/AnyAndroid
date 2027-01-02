#!/usr/bin/env bash
# The manual check of the PC's real position, that no automatic test may read: to be run by its owner.
#
#   AA_INPUTS=C:/aosp tools/dev/try-location.sh        (Git Bash or MSYS2, from the repository)
#
# Opens samples/location-demo in a window, on Windows' own source (Windows.Devices.Geolocation). Choose "Precise" then
# "While using the app": Windows may ask its own question; the window then turns green with the position, or orange when
# its accuracy is 2 km or worse. It stays grey ("attendue") when Windows refuses or knows nothing (Settings > Privacy
# & security > Location). The position is only shown in the window: this script writes it nowhere, and removes the data of
# the run at the end. Nothing is changed in Windows' settings.
#
# Environment: AA_BUILD (build directory, default build), AA_INPUTS (output of tools/fetch-android-inputs.sh).
set -euo pipefail
build=$(cygpath -m "$(realpath "${AA_BUILD:-build}")")
inputs=$(cygpath -m "${AA_INPUTS:?AA_INPUTS: dossier produit par tools/fetch-android-inputs.sh}")
data=$(mktemp -d)
trap 'rm -rf "$data"' EXIT
unset AA_HOST_LOCATION  # Windows' own source
AA_HOST_MICROPHONE=none AA_HOST_SENSORS=none AA_HOST_VOICES=none AA_HOST_PRINTERS=none AA_HOST_RECOGNIZERS=none AA_HOST_HELLO=none AA_HOST_CAMERA=none "$build/apps/cli/anyandroid.exe" exec --window \
  --bootclasspath "$inputs/libcore17" --system-image "$inputs/aosp17/system.img" \
  --host-dex "$build/apps/cli/anyandroid-host.dex" --data-dir "$(cygpath -m "$data")" \
  "$build/samples/location-demo.apk" aa.host.ProcessLauncher com.anyandroid.samples.location
