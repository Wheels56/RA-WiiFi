"""Write the frame-counter Gecko code (sd:/codes/<GAMEID>.gct) for the Wii-only module.

USB Loader GX (Ocarina on, hook type VBI) runs this code on every vertical
retrace. It adds 1 to a counter at physical MEM1 0x2FF8, through the uncached
mirror 0xC0002FF8 so the value reaches RAM at once. The module polls that
counter and runs one achievement check per retrace, locked to the game's
frames; if the counter stops for a second (no code, loading), it falls back to
its 60 Hz timer. These are the same instructions WiiFlow's RA hook uses.

    python make_frame_gct.py OUT_DIR GAMEID [GAMEID ...]
"""
import os
import struct
import sys

CODE = [
    0x00D0C0DE, 0x00D0C0DE,  # GCT header
    0xC0000000, 0x00000003,  # C0: run 3 lines (6 instructions) of PowerPC code
    0x3D60C000,              # lis  r11, 0xC000      (uncached MEM1)
    0x818B2FF8,              # lwz  r12, 0x2FF8(r11)
    0x398C0001,              # addi r12, r12, 1
    0x918B2FF8,              # stw  r12, 0x2FF8(r11)
    0x4E800020,              # blr
    0x60000000,              # nop (pads to a whole line)
    0xF0000000, 0x00000000,  # end of codes
]


def main():
    if len(sys.argv) < 3:
        sys.exit(__doc__)
    out = sys.argv[1]
    os.makedirs(out, exist_ok=True)
    data = struct.pack(">%dI" % len(CODE), *CODE)
    for gid in sys.argv[2:]:
        if len(gid) != 6 or not gid.isalnum():
            sys.exit("not a 6-character game ID: " + gid)
        path = os.path.join(out, gid.upper() + ".gct")
        with open(path, "wb") as f:
            f.write(data)
        print("wrote", path)


if __name__ == "__main__":
    main()
