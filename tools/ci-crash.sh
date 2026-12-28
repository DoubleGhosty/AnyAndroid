#!/usr/bin/env bash
# tools/ci-crash.sh <dossier de construction>
# Après un ctest raté : pour chaque plantage du journal (« #00 pc … programme.exe+0x… »), le nom des
# fonctions de la pile et le code machine autour de la faute. La machine de la CI n'est plus là
# ensuite, et son compilateur n'est pas forcément celui du poste.
set -u
build=$1
log=$build/Testing/Temporary/LastTest.log
[ -f "$log" ] || exit 0
frames=$(tr -d '\r' < "$log" | grep -oE '#[0-9]+ pc [0-9a-f]+ +[A-Za-z0-9_]+\.exe\+0x[0-9a-f]+' | awk '!seen[$NF]++' | head -80)
[ -n "$frames" ] || { echo "aucun plantage dans $log"; exit 0; }
while read -r number _ _ where; do
  exe=$(find "$build" -name "${where%%+*}" -not -path '*/CMakeFiles/*' | head -1)
  [ -n "$exe" ] || continue
  base=$(objdump -p "$exe" | awk '/^ImageBase/ {print $2}')
  at=$((0x$base + ${where##*+}))
  printf '%s %s : %s\n' "$number" "$where" "$(addr2line -Cfie "$exe" "$(printf '%x' "$at")" | tr -d '\r' | paste -sd' ')"
  if [ "$number" = '#00' ]; then
    objdump -dC --no-show-raw-insn --start-address=$((at - 160)) --stop-address=$((at + 48)) "$exe" | tail -n +6
  fi
done <<< "$frames"
