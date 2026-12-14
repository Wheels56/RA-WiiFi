"""RetroAchievements hash of a Wii game stored as .wbfs (split .wbf1/.wbf2 too) or .iso.

Same steps as rcheevos' rc_hash_wii_disc (encrypted disc): the 0x80-byte header,
the region code at 0x4E000, then for each partition that isn't the update one,
its title metadata and the first 1024 clusters' data (0x7C00 bytes each).
WBFS leaves out blocks no file uses; those read as zeros here.

usage: python wii_hash.py [--check] FILE_OR_FOLDER...
  --check  look each hash up with RetroAchievements (gameid request)
Read-only: game files are only opened for reading."""
import glob, hashlib, json, os, struct, sys, urllib.parse, urllib.request


class WbfsDisc:
    def __init__(self, path):
        base = path[:-1] if path.lower().endswith(("wbf1", "wbf2", "wbf3")) else path
        self.files = [open(base, "rb")]
        for k in range(1, 10):
            p = base[:-1] + str(k)
            if not os.path.exists(p):
                break
            self.files.append(open(p, "rb"))
        self.split = os.path.getsize(base)
        f = self.files[0]
        hdr = f.read(12)
        if hdr[:4] != b"WBFS":
            raise ValueError("not a WBFS file")
        hd_sec_s, wbfs_sec_s = hdr[8], hdr[9]
        self.wbfs_sec = 1 << wbfs_sec_s
        n_wii_sec_per_disc = 143432 * 2
        n_blocks = n_wii_sec_per_disc >> (wbfs_sec_s - 15)
        f.seek(1 << hd_sec_s)
        self.head = f.read(0x100)
        self.wlba = struct.unpack(">%dH" % n_blocks, f.read(n_blocks * 2))
        self.missing = 0

    def _raw(self, off, n):
        out = b""
        while n:
            i, o = divmod(off, self.split)
            f = self.files[i]
            f.seek(o)
            k = min(n, self.split - o)
            d = f.read(k)
            if len(d) != k:
                raise IOError("short read")
            out += d
            off += k
            n -= k
        return out

    def read(self, off, n):
        out = b""
        while n:
            blk, o = divmod(off, self.wbfs_sec)
            k = min(n, self.wbfs_sec - o)
            w = self.wlba[blk] if blk < len(self.wlba) else 0
            if w:
                out += self._raw(w * self.wbfs_sec + o, k)
            else:
                out += b"\0" * k
                self.missing += k
            off += k
            n -= k
        return out


class IsoDisc:
    def __init__(self, path):
        self.f = open(path, "rb")
        self.missing = 0

    def read(self, off, n):
        self.f.seek(off)
        d = self.f.read(n)
        return d + b"\0" * (n - len(d))


def u32(b, o=0):
    return struct.unpack_from(">I", b, o)[0]


def ra_hash(disc):
    md5 = hashlib.md5()
    encrypted = disc.read(0x61, 1)[0] == 0
    if not encrypted:
        raise ValueError("decrypted disc image: not supported here")
    md5.update(disc.read(0, 0x80))
    md5.update(disc.read(0x4E000, 4))
    info = disc.read(0x40000, 32)
    parts = []
    for j in range(0, 8, 2):
        cnt, tab = u32(info, j * 4), u32(info, j * 4 + 4) << 2
        t = disc.read(tab, cnt * 8)
        parts += [(u32(t, i * 8) << 2, u32(t, i * 8 + 4)) for i in range(cnt)]
    if not parts:
        raise ValueError("no partitions")
    for off, kind in parts:
        if kind == 1:                     # update partition
            continue
        h = disc.read(off + 0x2A4, 8)
        tmd_size, tmd_off = u32(h), u32(h, 4) << 2
        md5.update(disc.read(off + tmd_off, min(tmd_size, 0x7C00)))
        h = disc.read(off + 0x2B8, 8)
        data_off, data_size = u32(h) << 2, u32(h, 4) << 2
        for i in range(min(data_size // 0x8000, 1024)):
            # (as rcheevos does: data_off is not added to the partition's offset,
            # so these come from near the start of the disc; RA's hashes depend on it)
            md5.update(disc.read(data_off + i * 0x8000 + 0x400, 0x7C00))
    return md5.hexdigest()


def ra_gameid(md5):
    q = urllib.parse.urlencode({"r": "gameid", "m": md5})
    req = urllib.request.Request("https://retroachievements.org/dorequest.php?" + q,
                                 headers={"User-Agent": "RA-WiiFi-hashcheck/0.1"})
    return json.load(urllib.request.urlopen(req, timeout=30)).get("GameID", 0)


def main():
    check = "--check" in sys.argv
    paths = []
    for a in [a for a in sys.argv[1:] if a != "--check"]:
        if os.path.isdir(a):
            paths += sorted(glob.glob(os.path.join(glob.escape(a), "**", "*.wbfs"), recursive=True))
            paths += sorted(glob.glob(os.path.join(glob.escape(a), "**", "*.iso"), recursive=True))
        else:
            paths.append(a)
    for p in paths:
        try:
            d = WbfsDisc(p) if p.lower().endswith(".wbfs") else IsoDisc(p)
            gid = d.read(0, 6).decode("ascii", "replace")
            ver = d.read(7, 1)[0]
            h = ra_hash(d)
            line = f"{gid} v{ver} {h} zeros {d.missing // 1024} KB"
            if check:
                line += f" RA game {ra_gameid(h)}"
        except Exception as e:  # keep going with the other games
            line = f"{os.path.basename(p)}: {e}"
        print(line, flush=True)


if __name__ == "__main__":
    main()
