"""Convert a linked big-endian ARM ELF into the IOS module layout (.app).

IOS wants: a fixed ELF header, then program headers where the segment holding
the IOS info table (physical address 0) is replaced by three entries -- PHDR,
NOTE (the info table) and a LOAD covering both -- followed by the other
segments packed back to back. This is the same transformation as the
community "stripios" tool (neimod / Hermes / Leseratte), reimplemented here.

usage: python mkiosmodule.py in.elf out.app
"""
import struct
import sys


def convert(elf: bytes) -> bytes:
    if elf[:4] != b"\x7fELF" or elf[5] != 2:
        raise ValueError("not a big-endian ELF")
    phoff, = struct.unpack_from(">I", elf, 0x1C)
    phnum, = struct.unpack_from(">H", elf, 0x2C)
    phent = [struct.unpack_from(">8I", elf, phoff + i * 32) for i in range(phnum)]
    # (type, offset, vaddr, paddr, filesz, memsz, flags, align)
    ios_idx = [i for i, p in enumerate(phent) if p[3] == 0]
    if not ios_idx:
        raise ValueError("IOS info table segment (paddr 0) not found")
    ios_i = ios_idx[-1]

    out_ph = []
    cur = 0x34
    vaddr = paddr = 0
    for i, p in enumerate(phent):
        if i == ios_i:
            start_off, start_v, start_p = cur, vaddr, paddr
            total = 0
            size = (phnum + 2) * 0x20
            out_ph.append((6, cur, paddr, vaddr, size, size, 0x00F00000, 4))  # PHDR
            cur += size; paddr += size; vaddr += size; total += size
            size = p[5]
            out_ph.append((4, cur, vaddr, paddr, size, size, 0x00F00000, 4))  # NOTE
            cur += size; paddr += size; vaddr += size; total += size
            out_ph.append((1, start_off, start_v, start_p, total, total, 0x00F00000, 0x4000))
        else:
            out_ph.append((p[0], cur, p[2], p[3], p[4], p[5], p[6] | 0xF00000, 4))
            cur += p[4]

    hdr = bytearray(elf[:0x34])
    struct.pack_into(">III", hdr, 4, 0x01020161, 0x01000000, 0)
    struct.pack_into(">II", hdr, 0x10, 0x20028, 1)
    struct.pack_into(">I", hdr, 0x1C, 0x34)  # phoff
    struct.pack_into(">I", hdr, 0x20, 0)     # shoff
    struct.pack_into(">I", hdr, 0x24, 0x606)  # flags
    struct.pack_into(">HHHHHH", hdr, 0x28, 0x34, 0x20, phnum + 2, 0, 0, 0)

    out = bytearray(hdr)
    for p in out_ph:
        out += struct.pack(">8I", *p)
    for p in phent:
        if p[4]:
            out += elf[p[1] : p[1] + p[4]]
    return bytes(out)


if __name__ == "__main__":
    src, dst = sys.argv[1], sys.argv[2]
    data = convert(open(src, "rb").read())
    open(dst, "wb").write(data)
    print(f"wrote {dst} ({len(data)} bytes)")
