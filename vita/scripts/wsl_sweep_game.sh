#!/bin/bash
# R0 compile sweep: syntax-check every file of the Xbox OptDebug build for the
# Vita (TARGET_VITA), in parallel, and keep each file's errors.
# Input: vita/xbox_build_files.txt (tools/xbox_build_files.py).
# Output: build/sweep/<file>.log and build/sweep/summary.txt
source /etc/profile.d/vitasdk.sh
R="$(cd "$(dirname "$0")/../.." && pwd)"
OUT="$R/build/sweep"; rm -rf "$OUT"; mkdir -p "$OUT"
cd "$R"
# Skipped: platform files the Vita replaces (Xbox engine, audio hardware,
# memcard, Xbox Live, x_files/IO already ported), and DXTLibrary (not in repo).
tr -d '\r' < vita/xbox_build_files.txt | grep -v '^#' \
 | grep -v -E 'DXTLibrary|MoviePlayer_Bink|/Xbox/|_xbox\.cpp$|_XBOX\.cpp$|XBOX/|xCore/x_files/|IOManager/' \
 | while read -r f; do [ -f "$f" ] && echo "$f"; done > "$OUT/files.txt"   # files this repo leaves out are skipped
export R OUT
check() {
  f=$1; log=$OUT/$(echo "$f" | tr '/' '_').log
  case "$f" in
    *.c) CC="arm-vita-eabi-gcc -std=gnu89"; LANG_FLAGS="-x c" ;;                  # zlib etc.: K&R C, as in the Xbox project
    *)   CC="arm-vita-eabi-g++ -std=c++98 -Wno-template-body -fpermissive"; LANG_FLAGS="-x c++" ;;
  esac
  $CC -fsyntax-only -mcpu=cortex-a9 -mfpu=neon -mthumb \
    -DTARGET_VITA -DCONFIG_OPTDEBUG -w -fmax-errors=20 \
    -I$R/xCore -I$R/Support -I$R/xCore/Auxiliary -I$R/xCore/x_files -I$R/xCore/Entropy \
    -I$R/xCore/Entropy/Audio -I$R/Apps/GameApp -I$R/Support/UserInterface \
    $LANG_FLAGS "$R/$f" > $log 2>&1 && rm -f $log
}
export -f check
xargs -a $OUT/files.txt -P 12 -I{} bash -c 'check "$@"' _ {}
n=$(wc -l < $OUT/files.txt); bad=$(ls $OUT/*.log 2>/dev/null | wc -l)
{
echo "files $n, with errors $bad"
echo "== first error per file, by message (top 40)"
for l in $OUT/*.log; do grep -m1 "error:" $l | sed -E 's/^[^ ]*error: //'; done \
  | sed -E "s/'[^']*'/'X'/g" | sort | uniq -c | sort -nr | head -40
echo "== missing headers"
grep -h -o -E "fatal error: [^:]+: No such file" $OUT/*.log | sort | uniq -c | sort -nr | head -30
} > $OUT/summary.txt
cat $OUT/summary.txt
