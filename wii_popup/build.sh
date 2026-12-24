#!/bin/bash
# Build the frame counter + icons code (WSL, devkitPPC at ~/dkp): bash wii_popup/build.sh
# X="-DDEMO=400" shows each icon in turn without the module.
set -e
cd "$(dirname "$0")"
B=${DEVKITPRO:-$HOME/dkp/opt/devkitpro}/devkitPPC/bin/powerpc-eabi
mkdir -p build
python3 icons/make_icons.py icons 2>/dev/null || echo "(icons.bin kept: Pillow not installed here)"
$B-gcc -mcpu=750 -mbig-endian -msoft-float -mmultiple -Os -fno-jump-tables -ffreestanding -fno-builtin \
  -fno-tree-loop-distribute-patterns -fno-move-loop-invariants -fno-schedule-insns2 -fira-algorithm=priority -fno-tree-ter -mno-sdata -Wall -Wextra $X -c popup.c -o build/popup.o
$B-gcc -mcpu=750 -c entry.S -o build/entry.o
$B-ld -T link.ld build/entry.o build/popup.o -o build/popup.elf
$B-objcopy -O binary build/popup.elf ${O:-popup.bin}
[ -n "$X" ] || python3 mkgct.py
