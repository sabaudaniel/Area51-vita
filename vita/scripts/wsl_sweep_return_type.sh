#!/bin/bash
# List every function that can fall off its end without a return (hidden by -w
# in the normal build). Builds the objects in build/vita_sweep; writes
# build/vita_sweep/return_type.txt (file:line: message, de-duplicated).
set -uo pipefail
source /etc/profile.d/vitasdk.sh
here="$(cd "$(dirname "$0")/.." && pwd)"
B="$here/../build/vita_sweep"
cmake -S "$here" -B "$B" -G Ninja -DCMAKE_BUILD_TYPE=Release -DVITA_SWEEP_RETURN_TYPE=ON >/dev/null
cmake --build "$B" --target game_obj x_files entropy_io -- -k 0 > "$B/sweep.log" 2>&1
grep -E "Wreturn-type" "$B/sweep.log" | sed -E 's|^.*area51-vita/||I' | sort -u > "$B/return_type.txt"
echo "return-type warnings: $(wc -l < "$B/return_type.txt") (build/vita_sweep/return_type.txt)"
