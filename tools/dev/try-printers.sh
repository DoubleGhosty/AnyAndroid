#!/usr/bin/env bash
# The manual check of the PC's real printers, that no automatic test may use: to be run by its owner.
#
#   AA_INPUTS=C:/aosp tools/dev/try-printers.sh [folder]      (Git Bash or MSYS2, from the repository)
#
# Lists in the terminal the names of the printers Windows has, then prints two pages on "Microsoft Print to PDF", into
# imprimante.pdf of that folder (default: printers-try, in the build directory), and reads them again. No other printer is asked
# or sent anything: no paper is used. The data of the run are removed, the file is kept.
#
# Environment: AA_BUILD (build directory, default build), AA_INPUTS (output of tools/fetch-android-inputs.sh).
set -euo pipefail
build=$(cygpath -m "$(realpath "${AA_BUILD:-build}")")
inputs=$(cygpath -m "${AA_INPUTS:?AA_INPUTS: dossier produit par tools/fetch-android-inputs.sh}")
out=${1:-$build/printers-try}
data=$(mktemp -d)
trap 'rm -rf "$data"' EXIT
mkdir -p "$out"
unset AA_HOST_PRINTERS  # Windows' own
run() {
  (cd "$out" && MSYS2_ARG_CONV_EXCL='*' AA_HOST_MICROPHONE=none AA_HOST_LOCATION=none AA_HOST_CAMERA=none AA_HOST_SENSORS=none \
    AA_HOST_VOICES=none AA_HOST_RECOGNIZERS=none AA_HOST_HELLO=none "$build/apps/cli/anyandroid.exe" exec --single-process \
    --bootclasspath "$inputs/libcore17" --system-image "$inputs/aosp17/system.img" \
    --host-dex "$build/apps/cli/anyandroid-host.dex" --data-dir "$(cygpath -m "$data")/$1" "${@:2}" \
    "$build/samples/basic-activity.apk" aa.host.ProcessLauncher com.anyandroid.samples.basic --probe aa.host.PrintersProbe)
}
rm -f "$out/imprimante.pdf"
run print
# The spooler writes the file after the last page.
for _ in $(seq 50); do [ -s "$out/imprimante.pdf" ] && break; sleep 0.2; done
sleep 1
run read --push "$(cygpath -m "$(realpath "$out")")/imprimante.pdf=/sdcard/imprimante.pdf"
echo "fichier : $(cygpath -m "$(realpath "$out")")/imprimante.pdf"
