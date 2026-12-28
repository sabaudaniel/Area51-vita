#!/bin/bash
# Dump the final macro set (gcc -E -dM) of every source file of area51_game into
# build/vita_macros/N.dm, then run tools/vita_macro_check.py on them. Finds macros
# that differ between files (layout mismatches) and numeric macros where the Vita
# took a PS2 value against an Xbox one. Needs a configured build/vita (wsl_build_game.sh).
set -uo pipefail
source /etc/profile.d/vitasdk.sh
here="$(cd "$(dirname "$0")/.." && pwd)"
root="$here/.."
B="$root/build/vita"
OUT="$root/build/vita_macros"
mkdir -p "$OUT"; rm -f "$OUT"/*.dm
cd "$B"
ninja -t commands area51_game | grep -E ' -c [^ ]+\.(cpp|c)( |$)' > "$OUT/cmds.txt"
i=0
while read -r cmd; do
  i=$((i+1))
  src=$(echo "$cmd" | sed -E 's/.* -c ([^ ]+).*/\1/')
  pp=$(echo "$cmd" | sed -E 's/ -o [^ ]+/ /; s/ -c ([^ ]+)/ -E -dM \1/')
  { echo "#SRC $src"; eval "$pp" 2>/dev/null; } > "$OUT/$i.dm" &
  if (( i % 12 == 0 )); then wait; fi
done < "$OUT/cmds.txt"
wait
python3 "$root/tools/vita_macro_check.py" "$OUT" "$root"
