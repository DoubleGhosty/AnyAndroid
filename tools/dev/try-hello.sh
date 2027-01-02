#!/usr/bin/env bash
# The manual check of Windows Hello itself, that no automatic test may open: to be run by the PC's owner.
#
#   AA_INPUTS=C:/aosp tools/dev/try-hello.sh [confirm|keys]      (Git Bash or MSYS2, from the repository)
#
# The window of the device opens, then Windows asks who is there in front of it, with the name of the sample ("Coffre") and its
# texts. What the application is told is in the terminal, on the lines "hello :".
#   (nothing)  seven requests, one after the other, whatever their titles say: recognize yourself at the first ("réussi, type 1"),
#              cancel the second ("erreur 10"), then as you like. "réussi" must never follow anything but a success in Windows.
#   confirm    the activity of KeyguardManager, four times: -1 when you were recognized, 0 in every other case.
#   keys       three requests, for keys that need you: the first and the third open them, and the second must be cancelled.
# While Windows asks, sending the application behind (Home) must close its prompt.
# Where Windows Hello is not set up: with nothing to ask, "appareil sûr : false" and errors only. The data of the run are removed.
#
# Environment: AA_BUILD (build directory, default build), AA_INPUTS (output of tools/fetch-android-inputs.sh).
set -euo pipefail
build=$(cygpath -m "$(realpath "${AA_BUILD:-build}")")
inputs=$(cygpath -m "${AA_INPUTS:?AA_INPUTS: dossier produit par tools/fetch-android-inputs.sh}")
case "${1:-}" in
  "") probe=aa.host.HelloProbe ;;
  confirm) probe='aa.host.HelloProbe$Confirmation' ;;
  keys) probe='aa.host.HelloProbe$Keys' ;;
  *) echo "usage : try-hello.sh [confirm|keys]" >&2; exit 2 ;;
esac
data=$(mktemp -d)
trap 'rm -rf "$data"' EXIT
unset AA_HOST_HELLO  # Windows' own
AA_HOST_MICROPHONE=none AA_HOST_LOCATION=none AA_HOST_CAMERA=none AA_HOST_SENSORS=none AA_HOST_VOICES=none AA_HOST_PRINTERS=none AA_HOST_RECOGNIZERS=none "$build/apps/cli/anyandroid.exe" exec --window \
  --bootclasspath "$inputs/libcore17" --system-image "$inputs/aosp17/system.img" \
  --host-dex "$build/apps/cli/anyandroid-host.dex" --data-dir "$(cygpath -m "$data")" \
  "$build/samples/hello-demo.apk" aa.host.ProcessLauncher com.anyandroid.samples.vault --probe "$probe"
