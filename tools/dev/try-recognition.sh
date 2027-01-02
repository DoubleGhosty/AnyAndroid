#!/usr/bin/env bash
# The manual check of the PC's real speech recognizer, that no automatic test may use: to be run by its owner.
#
#   AA_INPUTS=C:/aosp tools/dev/try-recognition.sh [folder]      (Git Bash or MSYS2, from the repository)
#
# A French voice of Windows writes a few sentences into files, which the French recognizer of Windows is then given through
# SpeechRecognizer: the terminal says what was said, then what was understood, with its confidence. Nothing is played, and the
# microphone is off (AA_HOST_MICROPHONE=none). The data of the run are removed; the files are kept in that folder (default:
# recognition-try, in the build directory).
#
# Environment: AA_BUILD (build directory, default build), AA_INPUTS (output of tools/fetch-android-inputs.sh).
set -euo pipefail
build=$(cygpath -m "$(realpath "${AA_BUILD:-build}")")
inputs=$(cygpath -m "${AA_INPUTS:?AA_INPUTS: dossier produit par tools/fetch-android-inputs.sh}")
out=${1:-$build/recognition-try}
data=$(mktemp -d)
trap 'rm -rf "$data"' EXIT
mkdir -p "$out"
unset AA_HOST_VOICES AA_HOST_RECOGNIZERS  # Windows' own
AA_HOST_MICROPHONE=none AA_HOST_LOCATION=none AA_HOST_CAMERA=none AA_HOST_SENSORS=none AA_HOST_PRINTERS=none AA_HOST_HELLO=none "$build/apps/cli/anyandroid.exe" exec \
  --bootclasspath "$inputs/libcore17" --system-image "$inputs/aosp17/system.img" \
  --host-dex "$build/apps/cli/anyandroid-host.dex" --data-dir "$(cygpath -m "$data")" --audio-summary \
  "$build/samples/recognition-demo.apk" aa.host.ProcessLauncher com.anyandroid.samples.recognition \
  --probe aa.host.RealRecognizerProbe
find "$data" -name 'dictee-*.wav' -exec cp {} "$out/" \;
echo "fichiers : $(cygpath -m "$out")"
