#!/usr/bin/env bash
# The manual check of the PC's real voices, that no automatic test may use: to be run by its owner.
#
#   AA_INPUTS=C:/aosp tools/dev/try-voices.sh [folder]      (Git Bash or MSYS2, from the repository)
#
# Lists in the terminal what Windows' own voices (Windows.Media.SpeechSynthesis) give an application, then has each of them
# say its name into a WAV file of that folder (default: voices-try, in the build directory). Nothing is played: listen to the
# files yourself. The data of the run are removed, the files are kept.
#
# Environment: AA_BUILD (build directory, default build), AA_INPUTS (output of tools/fetch-android-inputs.sh).
set -euo pipefail
build=$(cygpath -m "$(realpath "${AA_BUILD:-build}")")
inputs=$(cygpath -m "${AA_INPUTS:?AA_INPUTS: dossier produit par tools/fetch-android-inputs.sh}")
out=${1:-$build/voices-try}
data=$(mktemp -d)
trap 'rm -rf "$data"' EXIT
mkdir -p "$out"
unset AA_HOST_VOICES  # Windows' own
AA_HOST_MICROPHONE=none AA_HOST_LOCATION=none AA_HOST_CAMERA=none AA_HOST_SENSORS=none AA_HOST_PRINTERS=none AA_HOST_RECOGNIZERS=none AA_HOST_HELLO=none "$build/apps/cli/anyandroid.exe" exec \
  --bootclasspath "$inputs/libcore17" --system-image "$inputs/aosp17/system.img" \
  --host-dex "$build/apps/cli/anyandroid-host.dex" --data-dir "$(cygpath -m "$data")" --audio-summary \
  "$build/samples/speech-demo.apk" aa.host.ProcessLauncher com.anyandroid.samples.speech --probe aa.host.VoicesProbe
find "$data" -name 'voix-*.wav' -exec cp {} "$out/" \;
echo "fichiers : $(cygpath -m "$out")"
