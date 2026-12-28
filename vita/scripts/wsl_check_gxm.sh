#!/bin/bash
# Lists the GXM texture/attribute formats and shader-compiler files in VitaSDK.
H=/usr/local/vitasdk/arm-vita-eabi/include/psp2
G=$(ls $H/gxm.h $H/gxm/*.h 2>/dev/null | head -5)
echo "headers: $G"
grep -h -o -E "SCE_GXM_TEXTURE_(BASE_)?FORMAT_(UBC[0-9]|U8U8U8U8|U8|U1U5U5U5)\w*" $G | sort -u | head -12
grep -h -o -E "SCE_GXM_ATTRIBUTE_FORMAT_\w+" $G | sort -u | tr "\n" " "; echo
find /usr/local/vitasdk -iname "*shacc*" | head
