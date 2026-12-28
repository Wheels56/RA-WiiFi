#!/bin/bash
# Build the RA-WiiFi app (Homebrew Channel) in WSL: bash wii_hasher/build.sh  (devkitPPC unpacked at ~/dkp/opt/devkitpro)
set -e
DKP=${DEVKITPRO:-$HOME/dkp/opt/devkitpro}
HERE=$(cd "$(dirname "$0")" && pwd)
RH=$HERE/../third_party/rcheevos/src/rhash
OUT=${OUT:-$HERE/../release/sd_card/apps/rawifi_hasher}   # (X=... OUT=...: test builds)
mkdir -p "$HERE/build" "$OUT"
CC=$DKP/devkitPPC/bin/powerpc-eabi-gcc
FL=(-O2 -Wall "-fmacro-prefix-map=$HERE/=" -mrvl -mcpu=750 -meabi -mhard-float -DGEKKO "-I$DKP/libogc/include" "-I$RH" "-I$HERE/../wii_module/wiionly" -DFONT_BIN="\"$HERE/source/font.bin\"")
OBJ=()
for f in main drives image ntfs_ro parts setup ciosmap gfx ui ra_data net login rebuild; do
  $CC "${FL[@]}" $X -c "$HERE/source/$f.c" -o "$HERE/build/$f.o"; OBJ+=("$HERE/build/$f.o")
done
$CC "${FL[@]}" -Wno-all -c "$RH/md5.c" -o "$HERE/build/md5.o"
# HTTPS for sign-in: BearSSL + the module's ra_https.c (same settings as the cIOS build)
BEAR=$HERE/../third_party/bearssl; WO=$HERE/../wii_module/wiionly
BD=(-DBR_USE_URANDOM=0 -DBR_USE_WIN32_RAND=0 -DBR_USE_UNIX_TIME=0 -DBR_USE_WIN32_TIME=0 -DBR_RDRAND=0 -DBR_AES_X86NI=0 -DBR_SSE2=0 -DBR_POWER8=0 -DBR_amd64=0 -DBR_i386=0 -DBR_BE_UNALIGNED=0 -DBR_LE_UNALIGNED=0 -DBR_64=0 -DBR_ARMEL_CORTEXM_GCC=0 -DBR_INT128=0 -DBR_UMUL128=0 "-I$BEAR/inc" "-I$BEAR/src")
mkdir -p "$HERE/build/bear"
if [ ! -f "$HERE/build/bear/.done" ]; then
  for f in $(cd "$BEAR/src" && find . -name '*.c'); do
    o="$HERE/build/bear/$(echo "$f" | tr '/.' '__').o"; $CC "${FL[@]}" -Os -w "${BD[@]}" -c "$BEAR/src/$f" -o "$o" &
  done; wait; touch "$HERE/build/bear/.done"
fi
$CC "${FL[@]}" -Os "${BD[@]}" -DRA_HTTPS_GET "-I$WO" -c "$WO/ra_https.c" -o "$HERE/build/ra_https.o"
$CC "${FL[@]}" -Os "-I$WO" -c "$WO/wo_inflate.c" -o "$HERE/build/wo_inflate.o"
$CC -mrvl -mcpu=750 -meabi -mhard-float -Wl,--gc-sections "${OBJ[@]}" "$HERE/build/md5.o" "$HERE/build/ra_https.o" "$HERE/build/wo_inflate.o" "$HERE"/build/bear/*.o "-L$DKP/libogc/lib/wii" -lfat -lwiiuse -lbte -logc -lm -o "$HERE/build/hasher.elf"
$DKP/tools/bin/elf2dol "$HERE/build/hasher.elf" "$OUT/boot.dol"
cp "$HERE/meta.xml" "$HERE/icon.png" "$OUT/"   # (icon.png: make_icon.py)
# the Wii-only module, for the app's cIOS setup (build_wo.py --public first)
cp "$HERE/../release/wii_only_public/RAWIFI.app" "$OUT/RAWIFI.app"
ls -l "$OUT"
