#!/bin/bash
# Builds engine.bin (and engine.zip for the loader). DEVKITARM = devkitARM r60.
# usage: build.sh <output directory>
set -e
HERE=$(cd "$(dirname "$0")" && pwd); ROOT=$(cd "$HERE/../.." && pwd); OUT=${1:?output directory}
CC=$DEVKITARM/bin/arm-none-eabi-gcc; WO=$ROOT/wii_module/wiionly; RC=$ROOT/third_party/rcheevos; BEAR=$ROOT/third_party/bearssl
O=$OUT/obj; mkdir -p "$O"
DAYS=$(( $(date -u +%s) / 86400 + 719528 ))
ARCH="-mcpu=arm926ej-s -mthumb -mthumb-interwork -mbig-endian -mfloat-abi=soft"
CF="$ARCH -Os -ffreestanding -fno-builtin -fomit-frame-pointer -ffunction-sections -fdata-sections -fno-common -fno-strict-aliasing -fno-isolate-erroneous-paths-dereference -w -std=gnu99"
# (rcheevos' options: those of the Wii-only module, wii_module/wiionly/build_wo.py)
RCD="-DRC_NO_THREADS -DRC_COMPACT_OPERAND -DRC_JSON_INPLACE -DRC_DROP_INDIRECT_CONDITIONS -DRC_CLIENT_PREPARSED_TRIGGERS -DRC_CLIENT_RICH_PRESENCE_GATE -DRC_API_SLIM_FIELDS -DRC_INCREMENTAL_UPD -DRC_SHORT_CIRCUIT -DRC_DIRTY_EVAL -DRC_FAST_INDIRECT -DRC_CLIENT_LOG_WARN_ONLY -DRC_COND_SKIP -DRC_RESET_SKIP -DRC_ALIGN_CONDITIONS -DRC_FIXPOINT_SKIP -DRC_FOLLOW_CHANGES -DRC_FAST_FLOAT -DRC_EVAL_COUNTS -DRC_NO_RESOLVE_PROFILE -DRC_DISABLE_LUA -DNDEBUG"
RCI="-I$RC/include -I$RC/src -I$RC -I$ROOT/pc_app/native/pc_compat -include $HERE/gc_rc_prefix.h -I$HERE"
# What runs for every frame of the game: full ARM code, built for speed (a third fewer instructions).
HOT=${HOT_FLAGS--marm -O2 -fbuiltin}
hot() { case $1 in rc_client.c|memref.c|operand.c|condition.c|condset.c|trigger.c|lboard.c|value.c|gc_core.c|gc_engine.c|gc_update.c) echo "$HOT";; esac; }
BD=""; for d in URANDOM WIN32_RAND UNIX_TIME WIN32_TIME; do BD="$BD -DBR_USE_$d=0"; done
for d in RDRAND AES_X86NI SSE2 POWER8 amd64 i386 BE_UNALIGNED LE_UNALIGNED 64 ARMEL_CORTEXM_GCC INT128 UMUL128; do BD="$BD -DBR_$d=0"; done
RCD="$RCD $EXTRA"
BI="-I$BEAR/inc -I$BEAR/src"; WI="-I$HERE -I$WO -I$ROOT/wii_module/feas"
{
	for f in $(cd "$BEAR/src" && find . -name '*.c'); do
		m=""; case $(basename "$(dirname "$f")") in ec|int|mac|symcipher|hash) m=-marm;; esac
		echo "$BEAR/src/$f|bear_$(basename "$f" .c)|$BD $BI $m"
	done
	for f in "$RC"/src/rc_{client,util,compat,version}.c "$RC"/src/rapi/rc_api_{common,runtime,user,info}.c "$RC"/src/rcheevos/*.c "$RC/src/rhash/md5.c" "$ROOT/pc_app/native/rc_game_arena_pc.c" "$HERE/gc_consoleinfo.c"; do
		[ "$(basename "$f")" = consoleinfo.c ] || echo "$f|rc_$(basename "$f" .c)|$RCD $RCI $(hot "$(basename "$f")")"
	done
	for f in "$HERE/gc_core.c" "$HERE/gc_engine.c" "$HERE/gc_update.c" "$WO"/wo_{preparse,heap,libc,inflate}.c; do
		echo "$f|$(basename "$f" .c)|$RCD $RCI $WI $BD $BI -DRA_HTTPS_KEEP -DRA_WIIFI_VERSION=\"1.3.0\" -DWO_PLATFORM=\"GameCube\" -DWO_RP_MAX=16384 $EXTRA -DWO_UNKNOWN_ENDS -DWO_RESP_MAX=0x100000u -DENG_DAYS=${DAYS}u $(hot "$(basename "$f")")"
	done
	echo "$ROOT/wii_module/feas/json_slim.c|json_slim|"
	echo "$WO/ra_https.c|ra_https|$BD $BI $WI -DRA_HTTPS_KEEP"
} > "$O/jobs"
export CC CF O
# (the crypto library never changes: compiled once)
one() { IFS='|' read -r s n x <<< "$1"; case $n in bear_*) [ "$O/$n.o" -nt "$s" ] && return 0;; esac; IFS=' ' read -r -a a <<< "$CF $x"; "$CC" "${a[@]}" -c "$s" -o "$O/$n.o"; }
export -f one
# ($ROOT may have spaces: build from a path without them)
tr '\n' '\0' < "$O/jobs" | xargs -0 -P 8 -I{} bash -c 'one "$1" || exit 255' _ {}
cut -d'|' -f2 "$O/jobs" | sed "s#.*#$O/&.o#" > "$O/objs"
# From the C library only these: the rest (printf, dates...) is wo_libc.c's or never called.
# (Big-endian copies named outright: with these options the compiler offers little-endian ones.)
AR=$DEVKITARM/bin/arm-none-eabi-ar; LC=$DEVKITARM/arm-none-eabi/lib/be/libc.a
LG=$(ls "$DEVKITARM"/lib/gcc/arm-none-eabi/*/be/libgcc.a | head -1)
rm -rf "$O/libc"; mkdir -p "$O/libc"
(cd "$O/libc" && "$AR" x "$LC" $("$AR" t "$LC" | grep -xE '(libc_a|lib_a)-(memcpy(-stub)?|memset|memcmp|strlen|strcmp|strncmp|strchr)\.o'))
"$CC" $ARCH -nostartfiles -nostdlib -static -Wl,-T,"$HERE/engine.ld" -Wl,--gc-sections -Wl,-Map,"$OUT/engine.map" -o "$OUT/engine.elf" @"$O/objs" "$O"/libc/*.o "$LG"
"$DEVKITARM/bin/arm-none-eabi-objcopy" -O binary "$OUT/engine.elf" "$OUT/engine.bin"
python3 - "$OUT" <<'P'
import struct, sys, zipfile, zlib
p = sys.argv[1]; b = bytearray(open(p + "/engine.bin", "rb").read()); b += bytes(-len(b) % 32)
struct.pack_into(">II", b, 8, len(b), 0); struct.pack_into(">I", b, 12, zlib.crc32(b)); open(p + "/engine.bin", "wb").write(b)
z = zipfile.ZipFile(p + "/engine.zip", "w", zipfile.ZIP_DEFLATED, compresslevel=9); z.writestr(zipfile.ZipInfo("engine.bin"), bytes(b), zipfile.ZIP_DEFLATED, 9); z.close()
m, a, s, c, bs, be = struct.unpack(">6I", b[:24]); print("engine.bin %d bytes, memory to %08x (limit %08x)" % (len(b), be, 0x12850000))
P
