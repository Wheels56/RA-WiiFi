"""End-to-end test of the RA-WiiFi PC app without a Wii or the internet.

A simulated Wii speaks the module's side of the protocol exactly as wii_module/source/main.c and
net_link.c do (hello, IDENTIFY, watchlist chunks with CRC, empty chain table, snapshots, refetch
on WATCHLIST_UPDATE). A fake RetroAchievements server answers rcheevos with a two-achievement set:
one on a fixed address and one behind a pointer (the watchlist must grow to reach it).

run: python tests/test_sim.py
"""
import json
import socket
import struct
import sys
import threading
import time
import unittest
import urllib.parse
import zlib
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))
import wiira  # noqa: E402

SET = {
    "Success": True, "GameId": 1, "Title": "Test Game", "ConsoleId": 19, "ImageIconUrl": "",
    "RichPresenceGameId": 1, "RichPresencePatch": "",
    "Sets": [{
        "AchievementSetId": 1, "GameId": 1, "Title": "Test Game", "Type": "core", "ImageIconUrl": "",
        "Achievements": [
            {"ID": 101, "Title": "Five", "Description": "byte 0x1234 is 5", "Flags": 3, "Points": 5,
             "MemAddr": "0xH001234=5", "Author": "t", "BadgeName": "00001", "Created": 0, "Modified": 0,
             "Type": "", "Rarity": 0, "RarityHardcore": 0, "BadgeURL": "", "BadgeLockedURL": ""},
            {"ID": 102, "Title": "Pointer", "Description": "pointed-to byte is 7", "Flags": 3, "Points": 10,
             "MemAddr": "I:0xG002000&536870911_0xH000010=7", "Author": "t", "BadgeName": "00002",
             "Created": 0, "Modified": 0, "Type": "", "Rarity": 0, "RarityHardcore": 0,
             "BadgeURL": "", "BadgeLockedURL": ""},
        ],
        "Leaderboards": [],
    }],
}


class FakeRA:
    def __init__(self):
        self.awards = []

    def __call__(self, url, post, ctype):
        q = dict(urllib.parse.parse_qsl(urllib.parse.urlparse(url).query))
        if post:
            q.update(urllib.parse.parse_qsl(post.decode()))
        r = q.get("r")
        if r == "login2":
            body = {"Success": True, "User": "tester", "Token": "tok", "Score": 0, "SoftcoreScore": 0, "Messages": 0}
        elif r == "achievementsets":
            body = SET
        elif r == "startsession":
            body = {"Success": True, "Unlocks": [], "HardcoreUnlocks": [], "ServerNow": int(time.time())}
        elif r == "awardachievement":
            self.awards.append((int(q["a"]), q.get("h")))
            body = {"Success": True, "Score": 0, "SoftcoreScore": 5, "AchievementID": int(q["a"]),
                    "AchievementsRemaining": 1}
        else:
            body = {"Success": True}
        return 200, json.dumps(body).encode()


class SimWii:
    """The module's side of the link, over a socket pair."""

    def __init__(self, sock, game_id=b"RTSTE1"):
        self.link = wiira.Link(sock)
        self.game_id = game_id
        self.mem = {}
        self.wl = []
        self.wl_seq = 0
        self.frame = 0
        self.unlocked = []
        self.refetches = 0

    def xfer(self, req, pad):
        self.link.send(req)
        rep = self.link.recv(10)
        assert rep is not None, "no reply"
        return rep[pad:]

    def fetch_watchlist(self):
        self.wl = []
        idx = 0
        while True:
            req = struct.pack(">BBHH", 0x52, 0x07, 2, idx)
            rep = self.xfer(req, 6)
            assert rep[0] == 0xAE
            data_len = struct.unpack(">H", rep[4:6])[0]
            cidx, n, last, _ = struct.unpack(">HHBB", rep[6:12])
            assert cidx == idx
            crc = struct.unpack(">I", rep[6 + data_len:10 + data_len])[0]
            assert crc == zlib.crc32(rep[:6 + data_len]), "bad CRC"
            self.wl += [struct.unpack(">I", rep[12 + 4 * i:16 + 4 * i])[0] for i in range(n)]
            if last:
                return
            idx += 1

    def boot(self):
        self.link.send(b"WRA1" + self.game_id + b"\x01\x00")
        assert self.link.recv(30) == b"RDY1"
        rep = self.xfer(struct.pack(">BBH", 0x52, 0x01, 0), 4)
        assert rep[0] == 0xAE and struct.unpack(">I", rep[6:10])[0] == wiira.DEVICE_ID
        self.fetch_watchlist()
        rep = self.xfer(struct.pack(">BBHH", 0x52, 0x0B, 2, 0), 6)   # chain table: none
        assert struct.unpack(">HHHBB", rep[6:14]) == (0, 0, 0, 1, 0)

    def step(self):
        self.frame += 1
        vals = bytes(self.mem.get(a, 0) for a in self.wl)
        hdr = struct.pack(">IHHHHHH", self.frame, len(self.wl), self.wl_seq, 0, 0, 0, 0)
        body = hdr + vals
        rep = self.xfer(struct.pack(">BBH", 0x52, 0x03, len(body)) + body, 0)
        evt = rep[2]
        if evt == wiira.EVT_WATCHLIST_UPDATE:
            total, chunks, seq = struct.unpack(">HHH", rep[6:12])
            self.fetch_watchlist()
            assert len(self.wl) == total
            self.wl_seq = seq
            self.refetches += 1
        elif evt == wiira.EVT_ACHIEVEMENT:
            aid, tlen = struct.unpack(">IB", rep[6:11])
            self.unlocked.append((aid, rep[11:11 + tlen].decode()))

    def put32(self, addr, value):
        for i, b in enumerate(struct.pack(">I", value)):
            self.mem[addr + i] = b


class SimTest(unittest.TestCase):
    def test_achievements_over_the_link(self):
        ra = FakeRA()
        rc = wiira.RC(http=ra)
        self.assertEqual(rc.login_token("tester", "tok")[0], 0)
        settings = {"games": {"RTSTE1": "0123456789abcdef0123456789abcdef"}}
        a, b = socket.socketpair()
        session = wiira.Session(rc, wiira.Link(a), settings)
        t = threading.Thread(target=lambda: self._run(session), daemon=True)
        t.start()
        wii = SimWii(b)
        wii.boot()
        self.assertIn(0x1234, wii.wl, "the fixed address is watched from the start")
        self.assertIn(0x2000, wii.wl, "the pointer itself is watched from the start")
        for _ in range(5):
            wii.step()
        self.assertEqual(wii.unlocked, [])
        wii.mem[0x1234] = 5
        for _ in range(3):
            wii.step()
        self.assertEqual([u[0] for u in wii.unlocked], [101])
        # The game sets the pointer: the app must ask for 0x3010 before it can evaluate.
        wii.put32(0x2000, 0x80003000)
        for _ in range(4):
            wii.step()
        self.assertIn(0x3010, wii.wl, "the watchlist grew to the pointed-to byte")
        self.assertGreaterEqual(wii.refetches, 1)
        wii.mem[0x3010] = 7
        for _ in range(3):
            wii.step()
        self.assertEqual([u[0] for u in wii.unlocked], [101, 102])
        deadline = time.monotonic() + 5
        while len(ra.awards) < 2 and time.monotonic() < deadline:
            wii.step()
            time.sleep(0.05)
        self.assertEqual(sorted(x[0] for x in ra.awards), [101, 102])
        self.assertTrue(all(h == "0" for _, h in ra.awards), "casual (softcore) unlocks only")
        b.close()
        t.join(5)

    def test_reconnect_mid_game(self):
        """The link drops and the app reconnects: the Wii keeps its watchlist and only says hello
        again (net_link.c relink); the app must bring the two lists back in step."""
        ra = FakeRA()
        rc = wiira.RC(http=ra)
        rc.login_token("tester", "tok")
        settings = {"games": {"RTSTE1": "0123456789abcdef0123456789abcdef"}}
        a, b = socket.socketpair()
        t = threading.Thread(target=lambda: self._run(wiira.Session(rc, wiira.Link(a), settings)), daemon=True)
        t.start()
        wii = SimWii(b)
        wii.boot()
        wii.put32(0x2000, 0x80003000)
        for _ in range(4):
            wii.step()
        self.assertIn(0x3010, wii.wl)
        a.close()
        b.close()
        t.join(5)
        # New connection: hello only, then snapshots with the Wii's old list and sequence.
        a, b = socket.socketpair()
        t = threading.Thread(target=lambda: self._run(wiira.Session(rc, wiira.Link(a), settings)), daemon=True)
        t.start()
        wii.link = wiira.Link(b)
        wii.link.send(b"WRA1RTSTE1\x01\x00")
        self.assertEqual(wii.link.recv(30), b"RDY1")
        before = wii.refetches
        for _ in range(6):
            wii.step()
        self.assertGreater(wii.refetches, before, "the app republished its list")
        wii.mem[0x3010] = 7
        for _ in range(3):
            wii.step()
        self.assertEqual([u[0] for u in wii.unlocked], [102])
        b.close()
        t.join(5)

    def test_unsupported_hash_asks_again(self):
        """A hash that loads no achievements (an untested game version) makes the app ask for
        another; the server's notice is logged, not sent to the Wii as an unlock."""
        BAD = "ffffffffffffffffffffffffffffffff"
        GOOD = "0123456789abcdef0123456789abcdef"
        notice = {"ID": 101000001, "Title": "Unsupported Game Version", "Description": "untested",
                  "Flags": 3, "Points": 0, "MemAddr": "1=1", "Author": "", "BadgeName": "", "Created": 0,
                  "Modified": 0, "Type": "", "Rarity": 0, "RarityHardcore": 0, "BadgeURL": "",
                  "BadgeLockedURL": ""}
        unsupported = json.loads(json.dumps(SET))
        unsupported["Title"] = "Unsupported Game Version (Test Game)"
        unsupported["Sets"][0]["Achievements"] = [notice]
        ra = FakeRA()
        fake = ra.__call__

        def http(url, post, ctype):
            q = urllib.parse.parse_qs(post.decode() if post else "")
            if q.get("r") == ["achievementsets"] and q.get("m") == [BAD]:
                return 200, json.dumps(unsupported).encode()
            return fake(url, post, ctype)

        rc = wiira.RC(http=http)
        rc.login_token("tester", "tok")
        asked = []
        saved = wiira.ask_hash, wiira.save_settings
        wiira.ask_hash = lambda gid: asked.append(gid) or GOOD
        wiira.save_settings = lambda s: None
        try:
            settings = {"games": {"RTSTE1": BAD}, "_interactive": True}
            a_, b = socket.socketpair()
            t = threading.Thread(target=lambda: self._run(wiira.Session(rc, wiira.Link(a_), settings)),
                                 daemon=True)
            t.start()
            wii = SimWii(b)
            wii.boot()
            self.assertEqual(asked, ["RTSTE1"], "asked for another hash")
            self.assertEqual(settings["games"]["RTSTE1"], GOOD)
            self.assertIn(0x1234, wii.wl, "the good set's addresses are watched")
            for _ in range(3):
                wii.step()
            self.assertEqual(wii.unlocked, [], "no notice was sent to the Wii as an unlock")
            b.close()
            t.join(5)
        finally:
            wiira.ask_hash, wiira.save_settings = saved

    def test_notice_is_not_an_unlock(self):
        """Server notices (IDs from 101000001) are logged, never passed to the Wii; real unlocks are."""
        ra = FakeRA()
        rc = wiira.RC(http=ra)
        rc.login_token("tester", "tok")
        real_events = rc.events
        queued = [[(1, 101000002, 0, "Warning: Unknown Emulator - no hardcore")],
                  [(1, 555, 3, "Real One - a real unlock")]]
        rc.events = lambda: (queued.pop(0) if queued else []) + real_events()
        settings = {"games": {"RTSTE1": "0123456789abcdef0123456789abcdef"}}
        a_, b = socket.socketpair()
        t = threading.Thread(target=lambda: self._run(wiira.Session(rc, wiira.Link(a_), settings)), daemon=True)
        t.start()
        wii = SimWii(b)
        wii.boot()
        for _ in range(4):
            wii.step()
        self.assertEqual(wii.unlocked, [(555, "Real One")])
        b.close()
        t.join(5)

    @staticmethod
    def _run(session):
        try:
            session.run()
        except (ConnectionError, OSError):
            pass


if __name__ == "__main__":
    unittest.main(verbosity=2)
