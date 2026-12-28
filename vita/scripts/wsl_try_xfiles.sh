#!/bin/bash
# Compile every x_files source for the Vita one by one and summarise errors.
source /etc/profile.d/vitasdk.sh
root="$(cd "$(dirname "$0")/../.." && pwd)"
out=/tmp/xfiles_try; rm -rf $out; mkdir -p $out
cd "$root/xCore/x_files/Implementation"
for f in *.cpp; do
  case $f in x_threads_pc.cpp|x_threads_ps2.cpp|x_threads_xbox.cpp|x_tool.cpp|x_profile.cpp|x_bitmap_dxtc.cpp) continue;; esac
  arm-vita-eabi-g++ -c -std=c++98 -O1 -mcpu=cortex-a9 -mfpu=neon -mthumb \
    -DTARGET_VITA -DCONFIG_OPTDEBUG -w -Wno-template-body -fno-exceptions -fno-rtti \
    -I"$root/xCore/x_files" -I"$root/xCore" -I"$root/xCore/Entropy" \
    "$f" -o $out/${f%.cpp}.o 2> $out/${f%.cpp}.err
  n=$(grep -c "error" $out/${f%.cpp}.err)
  printf "%-26s %s\n" "$f" "$( [ -s $out/${f%.cpp}.o ] && echo OK || echo "FAIL ($n errors)")"
done
