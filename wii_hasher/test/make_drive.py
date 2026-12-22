"""Make test games and a drive image (run as root in Linux/WSL; needs ntfs-3g and dosfstools).
usage: python3 make_drive.py WORKDIR   -> WORKDIR/A.iso.. and WORKDIR/drive.img
Partitions: FAT32, NTFS (with badly broken-up files) and, in an extended partition, WBFS."""
import os, random, struct, subprocess, sys
W = sys.argv[1]; os.makedirs(W, exist_ok=True); MB = 1 << 20
def game(gid, seed, ver=0, size=48 * MB):
    r = random.Random(seed); b = bytearray(r.randbytes(size))
    b[0:0x400] = bytes(0x400); b[0:6] = gid; b[7] = ver; struct.pack_into(">I", b, 0x18, 0x5D1C9EA3); b[0x20:0x2B] = b"Test game %c" % gid[3]
    b[0x40000:0x40100] = bytes(0x100)
    struct.pack_into(">II", b, 0x40000, 2, 0x40020 >> 2); struct.pack_into(">4I", b, 0x40020, 0x50000 >> 2, 1, 0x2800000 >> 2, 0)
    for po in (0x50000, 0x2800000):
        struct.pack_into(">II", b, po + 0x2A4, 0x208 + seed * 4, 0x2C0 >> 2); struct.pack_into(">II", b, po + 0x2B8, 0x20000 >> 2, 0x2000000 >> 2 if po > 0x50000 else 0x100000 >> 2)
    return bytes(b)
BS = 21                                            # 2 MB WBFS blocks
def wbfs(games, hs=9, total=None):
    n = (143432 * 2) >> (BS - 15); info = (0x100 + n * 2 + (1 << hs) - 1) & ~((1 << hs) - 1); B = 1 << BS
    head = bytearray(B); out = [head]; nxt = 1
    struct.pack_into(">4sIBBBB", head, 0, b"WBFS", 0, hs, BS, 1, 0)
    for slot, g in games:
        head[12 + slot] = 1; at = (1 << hs) + slot * info; head[at:at + 0x100] = g[:0x100]
        for i in range(0, len(g), B):
            struct.pack_into(">H", head, at + 0x100 + i // B * 2, nxt); nxt += 1; out.append(g[i:i + B].ljust(B, b"\0"))
    b = b"".join(out); struct.pack_into(">I", head, 4, len(b) >> hs); return bytes(head) + b[B:]
G = {k: game(b"TST%c01" % k.encode(), i + 1, i % 2) for i, k in enumerate("ABCDEFGH")}
for k, g in G.items(): open(f"{W}/{k}.iso", "wb").write(g)
sh = lambda c: subprocess.run(c, shell=True, check=True, stdout=subprocess.DEVNULL)
F, N = 200 * MB, 700 * MB; wb = wbfs([(0, G["G"]), (5, G["H"])])
img = f"{W}/drive.img"; total = MB + F + N + 2 * MB + len(wb) + MB
with open(img, "wb") as f:
    f.truncate(total); m = bytearray(512); s = lambda x: x // 512
    def ent(t, i, ty, st, n): struct.pack_into("<B3xB3xII", t, 446 + 16 * i, 0, ty, st, n)
    ent(m, 0, 0x0C, s(MB), s(F)); ent(m, 1, 7, s(MB + F), s(N)); ent(m, 2, 0x0F, s(MB + F + N), s(2 * MB + len(wb))); m[510:] = b"\x55\xaa"; f.write(m)
    e = bytearray(512); ent(e, 0, 0x0B, s(MB), s(len(wb))); e[510:] = b"\x55\xaa"; f.seek(MB + F + N); f.write(e); f.seek(2 * MB + F + N); f.write(wb)
sh(f"mkfs.vfat -F 32 -s 2 --offset {s(MB)} {img} {F // 1024}")
sh(f"rm -f {W}/n.img; truncate -s {N} {W}/n.img; mkntfs -F -Q -q -c 4096 {W}/n.img; mkdir -p {W}/m")
def put(root):
    os.makedirs(root + "/wbfs", exist_ok=True); return root + "/wbfs/"
sh(f"mount -o loop,offset={MB} {img} {W}/m")
p = put(f"{W}/m"); open(p + "TSTA01.wbfs", "wb").write(wbfs([(0, G["A"])])); os.makedirs(p + "Test B [TSTB01]"); open(p + "Test B [TSTB01]/TSTB01.iso", "wb").write(G["B"])
os.makedirs(f"{W}/m/apps/usbloader_gx"); sh(f"umount {W}/m")
sh(f"ntfs-3g {W}/n.img {W}/m"); p = put(f"{W}/m")
for i in range(300): os.makedirs(p + f"Folder number {i:03d} with quite a long name")       # a folder too big for one record
os.makedirs(p + "Pok\u00e9 [TSTC01]"); w = wbfs([(0, G["C"])]); cut = 30 * MB
open(p + "Pok\u00e9 [TSTC01]/TSTC01.wbfs", "wb").write(w[:cut]); open(p + "Pok\u00e9 [TSTC01]/TSTC01.wbf1", "wb").write(w[cut:])
open(p + "TSTD01.ISO", "wb").write(G["D"])
# E: broken into thousands of runs, so its record overflows into others: fill the drive with 8 KB files, delete every other one
os.makedirs(f"{W}/m/fill"); st = os.statvfs(f"{W}/m"); big = st.f_bavail * 4096 - 130 * MB
with open(f"{W}/m/big", "wb") as f: f.write(bytes(big))
k = 0
try:
    while k < 14000: open(f"{W}/m/fill/{k}", "wb").write(b"x" * 8192); k += 1
except OSError: pass
with open(f"{W}/m/big2", "wb") as f:
    try:
        while True: f.write(bytes(MB)); f.flush()
    except OSError: pass
for i in range(0, k, 2): os.remove(f"{W}/m/fill/{i}")
os.sync(); open(p + "TSTE01.iso", "wb").write(G["E"]); sh(f"umount {W}/m")
with open(img, "r+b") as f, open(f"{W}/n.img", "rb") as n:
    f.seek(MB + F)
    while (b := n.read(8 * MB)): f.write(b)
