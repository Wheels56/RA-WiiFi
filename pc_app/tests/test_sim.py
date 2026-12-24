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
        self.refetches = self.appends = 0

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
        elif evt == wiira.EVT_WATCHLIST_APPEND:
            seq, n = struct.unpack(">HH", rep[6:10])
            if seq == (self.wl_seq + 1) & 0xFFFF:   # (main.c drops any other)
                self.wl += struct.unpack(f">{n}I", rep[10:10 + 4 * n])
                self.wl_seq = seq
                self.appends += 1
        elif evt == wiira.EVT_ACHIEVEMENT:
            aid, tlen = struct.unpack(">IB", rep[6:11])
            self.unlocked.append((aid, rep[11:11 + tlen].decode()))

    def put32(self, addr, value):
        for i, b in enumerate(struct.pack(">I", value)):
            self.mem[addr + i] = b


class SimStreamWii(SimWii):
    """The stream side (hello version 2): records every frame, sends what piled up as one batch,
    keeps records until a reply confirms them, as main.c's stream code does."""

    def __init__(self, sock, game_id=b"RTSTE1", stream_id=0x1234, md5=b""):
        super().__init__(sock, game_id)
        self.md5 = md5          # from the hasher app's table (hello version 3)
        self.stream_id = stream_id
        self.recs = []          # (seq, bytes) not yet confirmed
        self.next_seq = 1
        self.prev = None        # (wl_seq, values) of the last record
        self.force_full = False

    def hello(self):
        self.link.send(b"WRA1" + self.game_id + (b"\x03\x01" + self.md5 if self.md5 else b"\x02\x00"))
        rep = self.link.recv(30)
        assert rep[:4] == b"RDY2", rep
        pid, plast = struct.unpack(">II", rep[4:12])
        if pid == self.stream_id and self.recs and plast >= self.recs[0][0] - 1:
            self.recs = [r for r in self.recs if r[0] > plast]
        else:
            self.recs = []
            self.force_full = True

    def boot(self):
        self.hello()
        rep = self.xfer(struct.pack(">BBH", 0x52, 0x01, 0), 4)
        assert rep[0] == 0xAE
        self.fetch_watchlist()
        self.xfer(struct.pack(">BBHH", 0x52, 0x0B, 2, 0), 6)

    def capture(self):
        self.frame += 1
        vals = bytes(self.mem.get(a, 0) for a in self.wl)
        if self.force_full or self.prev is None or self.prev[0] != self.wl_seq or len(self.prev[1]) != len(vals):
            body = struct.pack(">BIHH", wiira.REC_FULL, self.frame, self.wl_seq, len(vals)) + vals
            self.force_full = False
        elif vals == self.prev[1]:
            body = struct.pack(">BI", wiira.REC_SAME, self.frame)
        else:
            bm = bytearray((len(vals) + 7) // 8)
            changed = bytearray()
            for i, (a, b) in enumerate(zip(self.prev[1], vals)):
                if a != b:
                    bm[i >> 3] |= 1 << (i & 7)
                    changed.append(b)
            body = struct.pack(">BI", wiira.REC_DELTA, self.frame) + bytes(bm) + bytes(changed)
        self.prev = (self.wl_seq, vals)
        self.recs.append((self.next_seq, struct.pack(">H", len(body)) + body))
        self.next_seq += 1

    def send_batch(self):
        """Send everything recorded; the reply confirms it. Returns the reply's event type."""
        if not self.recs:
            return None
        sent = list(self.recs)
        payload = struct.pack(">IIH", self.stream_id, sent[0][0], len(sent)) + b"".join(r for _, r in sent)
        rep = self.xfer(struct.pack(">BBH", 0x52, wiira.CMD_SNAPSHOT_BATCH, len(payload)) + payload, 0)
        self.recs = self.recs[len(sent):]
        evt = rep[2]
        if evt == wiira.EVT_WATCHLIST_UPDATE:
            total, chunks, seq = struct.unpack(">HHH", rep[6:12])
            self.fetch_watchlist()
            assert len(self.wl) == total
            self.wl_seq = seq
            self.refetches += 1
        elif evt == wiira.EVT_WATCHLIST_APPEND:
            seq, n = struct.unpack(">HH", rep[6:10])
            if seq == (self.wl_seq + 1) & 0xFFFF:   # (main.c drops any other)
                self.wl += struct.unpack(f">{n}I", rep[10:10 + 4 * n])
                self.wl_seq = seq
                self.appends += 1
        elif evt == wiira.EVT_ACHIEVEMENT:
            aid, tlen = struct.unpack(">IB", rep[6:11])
            self.unlocked.append((aid, rep[11:11 + tlen].decode()))
        return evt

    def run_frames(self, frames, per_batch=4):
        for i in range(frames):
            self.capture()
            if (i + 1) % per_batch == 0:
                self.send_batch()
        self.send_batch()


class StreamTest(unittest.TestCase):
    GOOD = {"games": {"RTSTE1": "0123456789abcdef0123456789abcdef"}}

    def start(self, rc, settings):
        a, b = socket.socketpair()
        session = wiira.Session(rc, wiira.Link(a), settings)
        t = threading.Thread(target=lambda: SimTest._run(session), daemon=True)
        t.start()
        return a, b, t, session

    def test_every_frame_is_checked(self):
        ra = FakeRA()
        rc = wiira.RC(http=ra)
        rc.login_token("tester", "tok")
        settings = dict(self.GOOD)
        a, b, t, session = self.start(rc, settings)
        wii = SimStreamWii(b)
        wii.boot()
        wii.run_frames(8)
        self.assertEqual(wii.unlocked, [])
        # A one-frame blip inside a batch: the old one-snapshot-per-round-trip link could miss it.
        wii.capture()
        wii.mem[0x1234] = 5
        wii.capture()
        wii.mem[0x1234] = 0
        wii.capture()
        wii.send_batch()
        wii.run_frames(4)
        self.assertEqual([u[0] for u in wii.unlocked], [101])
        self.assertEqual(session.frames, 8 + 3 + 4)
        # The pointer achievement: the list grows mid-stream, the Wii refetches, a full record follows.
        wii.put32(0x2000, 0x80003000)
        wii.run_frames(8)
        self.assertIn(0x3010, wii.wl)
        wii.mem[0x3010] = 7
        wii.run_frames(4)
        self.assertEqual([u[0] for u in wii.unlocked], [101, 102])
        b.close()
        t.join(5)

    def test_frames_kept_through_a_dropped_connection(self):
        ra = FakeRA()
        rc = wiira.RC(http=ra)
        rc.login_token("tester", "tok")
        settings = dict(self.GOOD)
        a, b, t, session = self.start(rc, settings)
        wii = SimStreamWii(b)
        wii.boot()
        wii.put32(0x2000, 0x80003000)
        wii.run_frames(12)
        self.assertIn(0x3010, wii.wl)
        a.close()
        b.close()
        t.join(5)
        # Wi-Fi gone: the Wii keeps recording; the blip happens during the gap.
        for i in range(30):
            if i == 10:
                wii.mem[0x3010] = 7
            if i == 11:
                wii.mem[0x3010] = 0
            wii.capture()
        a, b, t, session = self.start(rc, settings)
        wii.link = wiira.Link(b)
        wii.hello()
        self.assertEqual(len(wii.recs), 30, "the app had none of the gap's records")
        wii.run_frames(2)
        self.assertEqual([u[0] for u in wii.unlocked], [102], "the unlock during the gap was caught")
        self.assertEqual(session.frames, 32, "every kept frame was checked, with the same watchlist")
        b.close()
        t.join(5)

    def test_the_wiis_own_hash_wins(self):
        """The hash from the Wii (the hasher app's table) is used, not a saved one, and nobody is
        asked; pointed-to addresses arrive with a reply, without fetching the list again."""
        asked = []
        ra = FakeRA()

        def http(url, post, ctype):
            q = urllib.parse.parse_qs(post.decode() if post else "")
            if q.get("r") == ["achievementsets"]:
                asked.append(q["m"][0])
            return ra(url, post, ctype)

        rc = wiira.RC(http=http)
        rc.login_token("tester", "tok")
        a, b, t, session = self.start(rc, dict(self.GOOD, _interactive=True))
        wii = SimStreamWii(b, md5=b"a" * 32)
        wii.boot()
        self.assertEqual(asked, ["a" * 32])
        wii.put32(0x2000, 0x80003000)
        wii.run_frames(8)
        self.assertIn(0x3010, wii.wl)
        self.assertGreaterEqual(wii.appends, 1)
        self.assertEqual(wii.refetches, 0)
        wii.mem[0x3010] = 7
        wii.run_frames(4)
        self.assertEqual([u[0] for u in wii.unlocked], [102])
        b.close()
        t.join(5)

    def test_nothing_for_this_game(self):
        """RetroAchievements has no set for the Wii's hash: said once, and the connection is kept
        (no new tries every second)."""
        calls = []
        ra = FakeRA()

        def http(url, post, ctype):
            q = urllib.parse.parse_qs(post.decode() if post else "")
            calls.append(q.get("r"))
            if q.get("r") == ["achievementsets"]:
                return 404, json.dumps({"Success": False, "Status": 404, "Code": "not_found", "Error": "Unknown game."}).encode()
            return ra(url, post, ctype)

        rc = wiira.RC(http=http)
        rc.login_token("tester", "tok")
        a, b, t, session = self.start(rc, {"_interactive": True})
        link = wiira.Link(b)
        link.send(b"WRA1RTSTE1\x03\x00" + b"b" * 32)
        self.assertEqual(link.recv(10), b"NON1")
        self.assertTrue(t.is_alive(), "the connection stays")
        self.assertEqual(calls.count(["achievementsets"]), 1)
        b.close()
        t.join(5)
        self.assertFalse(t.is_alive())

    def test_game_started_again(self):
        """The same game after a reset of the Wii: a new stream, so progress starts over; and the
        app still catches what happens next."""
        ra = FakeRA()
        rc = wiira.RC(http=ra)
        rc.login_token("tester", "tok")
        resets = []
        real = rc.reset
        rc.reset = lambda: (resets.append(1), real())
        settings = dict(self.GOOD)
        a, b, t, session = self.start(rc, settings)
        wii = SimStreamWii(b)
        wii.boot()
        wii.put32(0x2000, 0x80003000)
        wii.run_frames(8)
        a.close()
        b.close()
        t.join(5)
        self.assertEqual(resets, [])
        a, b, t, session = self.start(rc, settings)
        wii = SimStreamWii(b, stream_id=0x9999)
        wii.boot()
        self.assertIn(0x3010, wii.wl, "(the old list, until the app sees it's a new start)")
        wii.run_frames(8)
        self.assertEqual(resets, [1])
        self.assertNotIn(0x3010, wii.wl)
        wii.put32(0x2000, 0x80004000)
        wii.run_frames(8)
        self.assertIn(0x4010, wii.wl)
        wii.mem[0x4010] = 7
        wii.run_frames(4)
        self.assertEqual([u[0] for u in wii.unlocked], [102])
        b.close()
        t.join(5)

    def test_full_list_starts_over(self):
        """Pointers that keep moving don't fill the watchlist up for good."""
        ra = FakeRA()
        rc = wiira.RC(http=ra)
        rc.login_token("tester", "tok")
        saved = wiira.MAX_WATCH
        wiira.MAX_WATCH = 12
        try:
            a, b, t, session = self.start(rc, dict(self.GOOD))
            wii = SimStreamWii(b)
            wii.boot()
            for k in range(20):
                wii.put32(0x2000, 0x80003000 + 0x100 * k)
                wii.run_frames(12)
                self.assertIn(0x3010 + 0x100 * k, wii.wl)
                self.assertLessEqual(len(wii.wl), 12)
            wii.mem[0x3010 + 0x100 * 19] = 7
            wii.run_frames(4)
            self.assertEqual([u[0] for u in wii.unlocked], [102])
            b.close()
            t.join(5)
        finally:
            wiira.MAX_WATCH = saved

    def test_batch_sent_twice_is_checked_once(self):
        ra = FakeRA()
        rc = wiira.RC(http=ra)
        rc.login_token("tester", "tok")
        settings = dict(self.GOOD)
        a, b, t, session = self.start(rc, settings)
        wii = SimStreamWii(b)
        wii.boot()
        for _ in range(5):
            wii.capture()
        kept = list(wii.recs)
        wii.send_batch()
        wii.recs = kept + wii.recs   # the reply was "lost": the Wii sends the same records again
        wii.capture()
        wii.send_batch()
        self.assertEqual(session.frames, 6)
        b.close()
        t.join(5)

    def test_cheats_switch_hardcore_off_only(self):
        """The module reports cheat codes (cheat_scan.h): hardcore goes off, casual unlocks go on."""
        ra = FakeRA()
        rc = wiira.RC(http=ra)
        rc.login_token("tester", "tok")
        rc.dll.rc_client_get_hardcore_enabled.restype = wiira.C.c_int
        rc.dll.rc_client_get_hardcore_enabled.argtypes = [wiira.C.c_void_p]
        a, b, t, session = self.start(rc, dict(self.GOOD))
        wii = SimStreamWii(b)
        wii.boot()
        rc.dll.rc_client_set_hardcore_enabled(rc.client, 1)   # (a future hardcore mode)
        rc.dll.rc_client_reset.argtypes = [wiira.C.c_void_p]
        rc.dll.rc_client_reset(rc.client)   # (switching hardcore on asks the player to reset)
        msg = b"CHEATS found: Gecko codes besides the frame counter are loaded"
        wii.xfer(struct.pack(">BBHB", 0x52, wiira.CMD_DEBUG_LOG, len(msg) + 1, len(msg)) + msg, 4)
        self.assertEqual(rc.dll.rc_client_get_hardcore_enabled(rc.client), 0)
        wii.run_frames(4)
        wii.mem[0x1234] = 5
        wii.run_frames(4)
        self.assertEqual([u[0] for u in wii.unlocked], [101], "casual unlocks are not blocked")
        b.close()
        t.join(5)

    def test_old_module_still_works(self):
        ra = FakeRA()
        rc = wiira.RC(http=ra)
        rc.login_token("tester", "tok")
        a, b, t, session = self.start(rc, dict(self.GOOD))
        wii = SimWii(b)
        wii.boot()   # hello version 1: RDY1 and one snapshot per round trip
        for _ in range(3):
            wii.step()
        wii.mem[0x1234] = 5
        for _ in range(3):
            wii.step()
        self.assertEqual([u[0] for u in wii.unlocked], [101])
        b.close()
        t.join(5)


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
        settings["_test"] = True             # Tools, "Test trophy": once, and only on the Wii
        for _ in range(3):
            wii.step()
        self.assertEqual([u[0] for u in wii.unlocked], [0])
        self.assertEqual(ra.awards, [])
        wii.unlocked.clear()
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


class GameCubeTest(unittest.TestCase):
    """Nintendont with the Wi-Fi link: one snapshot per frame, and it says when a game is starting."""

    start = StreamTest.start

    def test_every_frame_is_checked(self):
        rc = wiira.RC(http=FakeRA())
        rc.login_token("tester", "tok")
        settings = {}

        def connect(starting):
            a, b, t, session = self.start(rc, settings)
            wii = SimWii(b, b"GFTE01")
            wii.link.send(b"WRA1GFTE01\x03\x00" + b"a" * 32 + b"G" + bytes([starting]))
            self.assertEqual(wii.link.recv(30)[:3], b"RDY")
            wii.fetch_watchlist()
            return a, b, t, session, wii

        a, b, t, session, wii = connect(1)
        self.assertTrue(session.gamecube)
        for _ in range(4):
            wii.step()
        wii.mem[0x1234] = 5
        wii.step()
        wii.step()
        self.assertEqual([u[0] for u in wii.unlocked], [101])
        wii.frame += 4   # frames the Wii couldn't send still count towards timers
        n, real = [], rc.do_frame
        rc.do_frame = lambda: (n.append(1), real())
        wii.step()
        rc.do_frame = real
        self.assertEqual(len(n), 5)
        b.close()
        t.join(5)
        a, b, t, session, wii = connect(0)   # the connection dropped: carry on
        self.assertIn("_stream", settings)
        wii.step()
        b.close()
        t.join(5)
        a, b, t, session, wii = connect(1)   # the game was started again
        self.assertIsNone(session.last_frame)
        wii.step()
        b.close()
        t.join(5)


if __name__ == "__main__":
    unittest.main(verbosity=2)
