#!/bin/bash
# Host test of the Xbox shader assembly to Cg translator (no console needed).
# usage: test_xsh_cg.sh [fragment name prefix to print, e.g. PS0009]
set -euo pipefail
here="$(cd "$(dirname "$0")/../.." && pwd)"
out="${TMPDIR:-/tmp}/test_xsh_cg"
g++ -std=c++11 -Wall -Wextra -O1 -o "$out" "$here/vita/tests/test_xsh_cg.cpp" "$here/Support/Render/vita_xsh_cg.cpp"
"$out" "$here/Apps/GameApp/media" "${1:-}"
