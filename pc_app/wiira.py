"""RA-WiiFi: RetroAchievements for a real Wii over Wi-Fi (prototype).

The Wii runs the wii-ra-adapter RA module with a Wi-Fi link (RAWIFI.app in a cIOS). This app is
the other end, in place of the adapter's ESP32 board: it logs in to RetroAchievements, loads the
game's achievements with rcheevos (wiira_rc.dll), tells the Wii which memory to send, and
evaluates every snapshot it sends. Casual (softcore) mode only.

Double-click RA-WiiFi.exe (or run "python wiira.py" with no arguments): it signs you in the first
time, asks for a game's hash the first time you play it, then tracks achievements. Drop a Wii .iso
onto RA-WiiFi.exe to print its hash.

usage:
  python wiira.py login                    sign in once (saves a token, not your password)
  python wiira.py add-game GAMEID HASH     which RetroAchievements hash a game ID uses
  python wiira.py hash FILE.iso            print a Wii disc image's RetroAchievements hash
  python wiira.py run [--ip ADDRESS]       find the Wii (or use ADDRESS) and track achievements
"""
from __future__ import annotations

import ctypes as C
import getpass
import json
import os
import queue
import socket
import struct
import sys
import threading
import time
import urllib.error
import urllib.request
import zlib
from pathlib import Path

VERSION = "0.1"
UDP_PORT = 47830
TCP_PORT = 47831
HERE = Path(__file__).resolve().parent
RES = Path(getattr(sys, "_MEIPASS", HERE))   # where wiira_rc.dll is (inside RA-WiiFi.exe when built)
APPDIR = Path(os.environ.get("APPDATA", str(Path.home()))) / "RA-WiiFi"
OLD_APPDIR = APPDIR.parent / "WiiRA"   # before the rename: settings and logs move over once
SETTINGS = APPDIR / "settings.json"
USER_AGENT = f"RA-WiiFi/{VERSION} (Windows) rcheevos/12.3"

# ---- RA protocol (wii-ra-adapter main/gc_ra_protocol.h) ----------------------------------------
MAGIC_REQ, MAGIC_RESP = 0x52, 0xAE
CMD_IDENTIFY, CMD_LOAD_GAME, CMD_SNAPSHOT, CMD_POLL = 0x01, 0x02, 0x03, 0x04
CMD_GAME_RESET, CMD_STATUS, CMD_GET_WATCHLIST_CHUNK, CMD_ADDR_RESPONSE = 0x05, 0x06, 0x07, 0x08
CMD_DEBUG_LOG, CMD_RESET_CREDENTIALS, CMD_GET_CHAIN_CHUNK = 0x09, 0x0A, 0x0B
EVT_NONE, EVT_ACHIEVEMENT, EVT_WATCHLIST_UPDATE = 0x00, 0x01, 0x02
ST_GAME_LOADED, ST_ACTIVE = 0x06, 0x07
DEVICE_ID = 0x52410001
WARNING_ID = 101000001   # rcheevos: server notices posing as achievements (never submitted)
CHUNK_ADDRS = 1024
MAX_WATCH = 6144
PHASE_B = (CMD_SNAPSHOT, CMD_ADDR_RESPONSE)   # replies without the write-phase pad

# Game ID -> hash, from wii-ra-adapter's main/wii_game_hashes.h (only entries with a real hash).
KNOWN_GAMES = {
    "RMGE01": "4e0d0d2f2c5d3c13d758b027bbcc059f",  # Super Mario Galaxy (USA)
    "SUKE01": "ad50325115bee56a6ec875fed32aa711",  # Kirby's Return to Dream Land (USA)
}

_log_file = None


def log(msg: str) -> None:
    line = time.strftime("%H:%M:%S ") + msg
    print(line, flush=True)
    if _log_file:
        _log_file.write(line + "\n")
        _log_file.flush()


def open_log() -> None:
    global _log_file
    d = APPDIR / "logs"
    d.mkdir(parents=True, exist_ok=True)
    _log_file = open(d / time.strftime("wiira-%Y-%m-%d.log"), "a", encoding="utf-8")


def migrate_appdir() -> None:
    if not APPDIR.exists() and OLD_APPDIR.is_dir():
        import shutil
        shutil.copytree(OLD_APPDIR, APPDIR)


def load_settings() -> dict:
    try:
        return json.loads(SETTINGS.read_text(encoding="utf-8"))
    except (OSError, ValueError):
        return {}


def save_settings(s: dict) -> None:
    APPDIR.mkdir(parents=True, exist_ok=True)
    keep = {k: v for k, v in s.items() if not k.startswith("_")}   # "_" keys: this run only
    SETTINGS.write_text(json.dumps(keep, indent=2), encoding="utf-8")


def ask_hash(gid: str) -> str:
    """Interactive: ask for a game's RetroAchievements hash and remember it."""
    print(f"\nRA-WiiFi needs a RetroAchievements hash for the game {gid}. On retroachievements.org, open")
    print("the game's page, then 'Supported Game Files', and copy the hash under 'supported' that")
    print("matches your region. (Or drop the game's .iso on RA-WiiFi.exe.)")
    while True:
        md5 = input(f"Hash for {gid} (32 characters, Enter to skip): ").strip().lower()
        if not md5:
            return ""
        if len(md5) == 32 and all(c in "0123456789abcdef" for c in md5):
            return md5


# ---- rcheevos (wiira_rc.dll) ------------------------------------------------------------------
class Request(C.Structure):
    _fields_ = [("url", C.c_char_p), ("post_data", C.c_char_p), ("content_type", C.c_char_p)]


class Response(C.Structure):
    _fields_ = [("body", C.c_char_p), ("body_length", C.c_size_t), ("http_status_code", C.c_int)]


class User(C.Structure):
    _fields_ = [("display_name", C.c_char_p), ("username", C.c_char_p), ("token", C.c_char_p)]


class Game(C.Structure):
    _fields_ = [("id", C.c_uint32), ("console_id", C.c_uint32), ("title", C.c_char_p), ("hash", C.c_char_p)]


class Summary(C.Structure):
    _fields_ = [("num_core", C.c_uint32), ("num_unofficial", C.c_uint32), ("num_unlocked", C.c_uint32),
                ("num_unsupported", C.c_uint32), ("points_core", C.c_uint32), ("points_unlocked", C.c_uint32),
                ("pad", C.c_uint8 * 64)]


SERVER_CALL = C.CFUNCTYPE(None, C.POINTER(Request), C.c_void_p, C.c_void_p, C.c_void_p)
SERVER_DONE = C.CFUNCTYPE(None, C.POINTER(Response), C.c_void_p)
DONE_CB = C.CFUNCTYPE(None, C.c_int, C.c_char_p, C.c_void_p, C.c_void_p)
LOG_CB = C.CFUNCTYPE(None, C.c_char_p, C.c_void_p)


def http_call(url: str, post: bytes | None, content_type: str | None) -> tuple[int, bytes]:
    req = urllib.request.Request(url, data=post, headers={"User-Agent": USER_AGENT})
    if post is not None:
        req.add_header("Content-Type", content_type or "application/x-www-form-urlencoded")
    try:
        with urllib.request.urlopen(req, timeout=30) as r:
            return r.status, r.read()
    except urllib.error.HTTPError as e:
        return e.code, e.read()
    except (urllib.error.URLError, OSError):
        return -1, b""   # RC_API_SERVER_RESPONSE_RETRYABLE_CLIENT_ERROR: rc_client retries


class RC:
    """rc_client, with server calls run on a worker thread and answered on the caller's thread."""

    def __init__(self, http=http_call, dll_path: Path | None = None) -> None:
        self.dll = C.CDLL(str(dll_path or RES / "wiira_rc.dll"))
        d = self.dll
        d.wiira_cache_init.restype = C.c_int
        d.wiira_create.restype = C.c_void_p
        d.wiira_create.argtypes = [SERVER_CALL]
        d.wiira_pending.restype = C.c_uint32
        d.wiira_pending.argtypes = [C.c_void_p, C.POINTER(C.c_uint32), C.POINTER(C.c_uint8), C.c_uint32]
        d.wiira_addresses.restype = C.c_uint32
        d.wiira_addresses.argtypes = d.wiira_pending.argtypes
        d.wiira_cache_put.argtypes = [C.POINTER(C.c_uint32), C.POINTER(C.c_uint8), C.c_uint32]
        d.wiira_next_event.argtypes = [C.POINTER(C.c_uint32)] * 3 + [C.c_char_p, C.c_int]
        d.wiira_hash_file.argtypes = [C.c_char_p, C.c_char_p]
        d.wiira_install_events.argtypes = [C.c_void_p]
        for name in ("rc_client_do_frame", "rc_client_idle", "rc_client_unload_game"):
            getattr(d, name).argtypes = [C.c_void_p]
        d.rc_client_set_hardcore_enabled.argtypes = [C.c_void_p, C.c_int]
        d.rc_client_begin_login_with_password.argtypes = [C.c_void_p, C.c_char_p, C.c_char_p, DONE_CB, C.c_void_p]
        d.rc_client_begin_login_with_token.argtypes = [C.c_void_p, C.c_char_p, C.c_char_p, DONE_CB, C.c_void_p]
        d.rc_client_begin_load_game.argtypes = [C.c_void_p, C.c_char_p, DONE_CB, C.c_void_p]
        d.rc_client_get_user_info.restype = C.POINTER(User)
        d.rc_client_get_user_info.argtypes = [C.c_void_p]
        d.rc_client_get_game_info.restype = C.POINTER(Game)
        d.rc_client_get_game_info.argtypes = [C.c_void_p]
        d.rc_client_get_user_game_summary.argtypes = [C.c_void_p, C.POINTER(Summary)]
        if not d.wiira_cache_init():
            raise MemoryError("could not allocate the Wii memory cache")
        self.http = http
        self._done: queue.Queue = queue.Queue()
        self._jobs: queue.Queue = queue.Queue()
        self._server_cb = SERVER_CALL(self._server_call)   # keep references alive
        self.client = d.wiira_create(self._server_cb)
        d.rc_client_set_hardcore_enabled(self.client, 0)
        d.wiira_install_events(self.client)
        threading.Thread(target=self._worker, daemon=True).start()
        self._result: tuple[int, str] | None = None
        self._done_cb = DONE_CB(self._on_done)

    # server calls
    def _server_call(self, req, callback, callback_data, client) -> None:
        r = req.contents
        url = r.url.decode()
        post = r.post_data if r.post_data is not None else None
        ctype = r.content_type.decode() if r.content_type else None
        self._jobs.put((url, post, ctype, callback, callback_data))

    def _worker(self) -> None:
        while True:
            url, post, ctype, cb, data = self._jobs.get()
            status, body = self.http(url, post, ctype)
            self._done.put((cb, data, status, body))

    def pump(self) -> None:
        """Deliver finished server calls to rc_client (on this thread)."""
        while True:
            try:
                cb, data, status, body = self._done.get_nowait()
            except queue.Empty:
                return
            buf = C.create_string_buffer(body, len(body) + 1)
            resp = Response(C.cast(buf, C.c_char_p), len(body), status)
            SERVER_DONE(cb)(C.byref(resp), data)

    def _on_done(self, result, error, client, userdata) -> None:
        self._result = (result, (error or b"").decode("utf-8", "replace"))

    def _wait(self, timeout: float = 60.0) -> tuple[int, str]:
        end = time.monotonic() + timeout
        while self._result is None and time.monotonic() < end:
            self.pump()
            time.sleep(0.02)
        r, self._result = self._result, None
        return r if r is not None else (-1, "timed out")

    def login_password(self, user: str, password: str) -> tuple[int, str]:
        self.dll.rc_client_begin_login_with_password(self.client, user.encode(), password.encode(), self._done_cb, None)
        return self._wait()

    def login_token(self, user: str, token: str) -> tuple[int, str]:
        self.dll.rc_client_begin_login_with_token(self.client, user.encode(), token.encode(), self._done_cb, None)
        return self._wait()

    def user(self) -> tuple[str, str]:
        u = self.dll.rc_client_get_user_info(self.client)
        if not u:
            return "", ""
        return (u.contents.display_name or b"").decode(), (u.contents.token or b"").decode()

    def load_game(self, md5: str) -> tuple[int, str]:
        self.dll.rc_client_unload_game(self.client)
        self.dll.rc_client_begin_load_game(self.client, md5.encode(), self._done_cb, None)
        return self._wait(120.0)

    def game(self) -> tuple[int, str]:
        g = self.dll.rc_client_get_game_info(self.client)
        if not g:
            return 0, ""
        return g.contents.id, (g.contents.title or b"").decode("utf-8", "replace")

    def summary(self) -> Summary:
        s = Summary()
        self.dll.rc_client_get_user_game_summary(self.client, C.byref(s))
        return s

    def _list(self, fn) -> list[tuple[int, int]]:
        cap = 8192
        addrs = (C.c_uint32 * cap)()
        sizes = (C.c_uint8 * cap)()
        n = fn(self.client, addrs, sizes, cap)
        return [(addrs[i], sizes[i]) for i in range(n)]

    def pending(self) -> list[tuple[int, int]]:
        """Pointer-chain addresses rcheevos needs that no snapshot has brought yet."""
        return self._list(self.dll.wiira_pending)

    def addresses(self) -> list[tuple[int, int]]:
        """Every address rcheevos reads directly."""
        return self._list(self.dll.wiira_addresses)

    def cache_put(self, addrs: list[int], values: bytes) -> None:
        n = min(len(addrs), len(values))
        self.dll.wiira_cache_put((C.c_uint32 * n)(*addrs[:n]), (C.c_uint8 * n).from_buffer_copy(values[:n]), n)

    def cache_reset(self) -> None:
        self.dll.wiira_cache_reset()

    def do_frame(self) -> None:
        self.dll.rc_client_do_frame(self.client)

    def idle(self) -> None:
        self.dll.rc_client_idle(self.client)

    def events(self) -> list[tuple[int, int, int, str]]:
        out = []
        t, i, p = C.c_uint32(), C.c_uint32(), C.c_uint32()
        text = C.create_string_buffer(256)
        while self.dll.wiira_next_event(C.byref(t), C.byref(i), C.byref(p), text, 256):
            out.append((t.value, i.value, p.value, text.value.decode("utf-8", "replace")))
        return out

    def hash_file(self, path: str) -> str:
        out = C.create_string_buffer(33)
        return out.value.decode() if self.dll.wiira_hash_file(path.encode(), out) else ""


# ---- the Wii link ------------------------------------------------------------------------------
def discover(timeout: float = 1.5, also: tuple[str, ...] = ()) -> list[tuple[str, str]]:
    """Ask the network for Wiis running the module: [(ip, game id)]."""
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    s.setsockopt(socket.SOL_SOCKET, socket.SO_BROADCAST, 1)
    s.bind(("", 0))
    targets = {"255.255.255.255", *also}
    try:
        for info in socket.getaddrinfo(socket.gethostname(), None, socket.AF_INET):
            ip = info[4][0]
            if not ip.startswith("127."):
                targets.add(".".join(ip.split(".")[:3] + ["255"]))
    except OSError:
        pass
    for t in targets:
        try:
            s.sendto(b"WIIRA?", (t, UDP_PORT))
        except OSError:
            pass
    found: dict[str, str] = {}
    end = time.monotonic() + timeout
    try:
        while (left := end - time.monotonic()) > 0:
            s.settimeout(left)
            try:
                data, (src, _) = s.recvfrom(64)
            except (socket.timeout, OSError):
                break
            if data.startswith(b"WIIRA!") and len(data) >= 19:
                found[src] = data[13:19].decode("ascii", "replace")
    finally:
        s.close()
    return list(found.items())


class Link:
    """Frames over TCP: u16 big-endian length + bytes."""

    def __init__(self, sock: socket.socket) -> None:
        self.sock = sock
        self.buf = b""

    def send(self, data: bytes) -> None:
        self.sock.sendall(struct.pack(">H", len(data)) + data)

    def recv(self, timeout: float) -> bytes | None:
        end = time.monotonic() + timeout
        while True:
            if len(self.buf) >= 2:
                n = struct.unpack(">H", self.buf[:2])[0]
                if len(self.buf) >= n + 2:
                    frame, self.buf = self.buf[2:n + 2], self.buf[n + 2:]
                    return frame
            left = end - time.monotonic()
            if left <= 0:
                return None
            self.sock.settimeout(left)
            try:
                chunk = self.sock.recv(65536)
            except socket.timeout:
                return None
            if not chunk:
                raise ConnectionError("the Wii closed the connection")
            self.buf += chunk


def esp_header(status: int, evt: int = EVT_NONE, count: int = 0, data: bytes = b"") -> bytes:
    return struct.pack(">BBBBH", MAGIC_RESP, status, evt, count, len(data)) + data


class Session:
    """One connection to the Wii's module: answers its requests like the adapter's ESP32 does."""

    def __init__(self, rc: RC, link: Link, settings: dict) -> None:
        self.rc, self.link, self.settings = rc, link, settings
        self.game_id = ""
        self.wl: list[int] = []          # watched byte addresses (ours)
        self.wl_set: set[int] = set()
        self.published: list[int] = []   # the list the Wii has / is fetching
        self.seq = 0
        self.update_at = 0.0             # when we last told the Wii to refetch (0 = in sync)
        self.status = ST_GAME_LOADED
        self.unlocks: list[tuple[int, str]] = []
        self.frames = self.deferred = 0
        self.last_report = time.monotonic()

    # watchlist
    def grow(self, pend: list[tuple[int, int]]) -> int:
        added = 0
        for addr, size in pend:
            for a in range(addr, addr + max(1, size)):
                if a not in self.wl_set and len(self.wl) < MAX_WATCH:
                    self.wl.append(a)
                    self.wl_set.add(a)
                    added += 1
        if len(self.wl) >= MAX_WATCH:
            log(f"Warning: the watchlist is full ({MAX_WATCH} bytes); some achievements may not work")
        return added

    def handshake(self) -> bool:
        hello = self.link.recv(15)
        if not hello or hello[:4] != b"WRA1" or len(hello) < 10:
            log("The Wii didn't say hello; is it running the RA-WiiFi module?")
            return False
        gid = hello[4:10].decode("ascii", "replace")
        log(f"Wii connected, game ID {gid}")
        if gid != self.settings.get("_loaded_id") and not self.load(gid):
            return False
        self.game_id = gid
        self.rc.cache_reset()
        self.grow(self.rc.addresses())   # the fixed addresses and each pointer chain's root;
        self.grow(self.rc.pending())     # the rest of the chains resolve as frames arrive
        self.published = list(self.wl)
        self.seq = 0
        log(f"Watching {len(self.wl)} bytes of Wii memory to start with")
        self.link.send(b"RDY1")
        return True

    def load(self, gid: str) -> bool:
        """Load the game's achievements. Interactive: ask again while the hash is unknown or
        loads no achievements (an untested version of the game)."""
        interactive = self.settings.get("_interactive")
        md5 = self.settings.get("games", {}).get(gid) or KNOWN_GAMES.get(gid)
        while True:
            if not md5 and interactive and self.settings.get("_skipped") != gid:
                md5 = ask_hash(gid)
                if md5:
                    self.settings.setdefault("games", {})[gid] = md5
                    save_settings(self.settings)
                else:
                    self.settings["_skipped"] = gid   # don't ask again on every reconnect
            if not md5:
                log(f"No RetroAchievements hash known for {gid}. Add it with: RA-WiiFi.exe add-game {gid} <hash>")
                self.link.send(b"ERR1unknown game")
                return False
            log(f"Loading achievements for {gid} ({md5})...")
            r, err = self.rc.load_game(md5)
            if r != 0:
                log(f"Could not load the game: {err} ({r})")
                if not interactive:
                    self.link.send(b"ERR1" + err.encode()[:200])
                    return False
                md5 = ""
                continue
            gid_ra, title = self.rc.game()
            s = self.rc.summary()
            if s.num_core == 0:
                log(f"RetroAchievements has no achievements for that hash ({title}). If it says "
                    "'Unsupported Game Version', that version of the game hasn't been tested with the "
                    "set: use a hash from the supported list on the game's 'Supported Game Files' page.")
                if interactive:
                    md5 = ""
                    continue
            else:
                log(f"{title} (RA game {gid_ra}): {s.num_unlocked}/{s.num_core} achievements unlocked"
                    + (f", {s.num_unsupported} unsupported" if s.num_unsupported else ""))
            self.settings["_loaded_id"] = gid
            return True

    def run(self) -> None:
        if not self.handshake():
            return
        while True:
            req = self.link.recv(30)
            self.rc.pump()
            if req is None:
                self.rc.idle()
                log("Nothing from the Wii for 30 s")
                continue
            self.link.send(self.answer(req))
            if time.monotonic() - self.last_report > 60:
                self.last_report = time.monotonic()
                log(f"{self.frames} frames checked in the last minute ({self.deferred} waiting for memory); "
                    f"watching {len(self.wl)} bytes")
                self.frames = self.deferred = 0

    # requests
    def answer(self, req: bytes) -> bytes:
        if len(req) < 4 or req[0] != MAGIC_REQ:
            return b"\xff" * 4 + esp_header(self.status, data=struct.pack(">I", DEVICE_ID))
        cmd = req[1]
        pad = b"" if cmd in PHASE_B else b"\xff" * len(req)
        if cmd == CMD_IDENTIFY:
            return pad + esp_header(self.status, data=struct.pack(">I", DEVICE_ID))
        if cmd == CMD_GET_WATCHLIST_CHUNK:
            return pad + self.watchlist_chunk(struct.unpack(">H", req[4:6])[0])
        if cmd == CMD_GET_CHAIN_CHUNK:
            idx = struct.unpack(">H", req[4:6])[0]
            body = esp_header(self.status, data=struct.pack(">HHHBB", idx, 0, 0, 1, 0))   # no chain table
            return pad + body + struct.pack(">I", zlib.crc32(body))
        if cmd == CMD_SNAPSHOT:
            return self.snapshot(req)
        if cmd == CMD_DEBUG_LOG:
            n = req[4] if len(req) > 4 else 0
            log("Wii: " + req[5:5 + n].decode("ascii", "replace"))
            return b"\xff" * 4 + esp_header(self.status, data=struct.pack(">I", DEVICE_ID))
        if cmd == CMD_GAME_RESET:
            log("The game was reset")
        return pad + esp_header(self.status)

    def watchlist_chunk(self, idx: int) -> bytes:
        total = len(self.published)
        start = idx * CHUNK_ADDRS
        part = self.published[start:start + CHUNK_ADDRS]
        chunks = max(1, (total + CHUNK_ADDRS - 1) // CHUNK_ADDRS)
        data = struct.pack(">HHBB", idx, len(part), 1 if idx + 1 >= chunks else 0, 0)
        data += b"".join(struct.pack(">I", a) for a in part)
        body = esp_header(self.status, data=data)
        return body + struct.pack(">I", zlib.crc32(body))

    def publish(self, seq: int) -> bytes:
        self.seq = seq & 0xFFFF
        self.published = list(self.wl)
        self.update_at = time.monotonic()
        n = len(self.published)
        notify = struct.pack(">HHH", n, max(1, (n + CHUNK_ADDRS - 1) // CHUNK_ADDRS), self.seq)
        return esp_header(self.status, EVT_WATCHLIST_UPDATE, 0, notify)

    def snapshot(self, req: bytes) -> bytes:
        if len(req) < 20:
            return esp_header(self.status)
        frame, count, wl_seq = struct.unpack(">IHH", req[4:12])
        values = req[20:20 + count]
        if wl_seq != self.seq or count != len(self.published) or len(values) != count:
            # The Wii's list isn't ours (a reconnect, or a refetch still going): ask for ours.
            self.deferred += 1
            if not self.update_at or time.monotonic() - self.update_at > 3:
                return self.publish(wl_seq + 1)
            return esp_header(self.status)
        self.update_at = 0.0
        self.status = ST_ACTIVE
        self.rc.cache_put(self.published, values)
        if self.grow(self.rc.pending()):
            self.deferred += 1   # a pointer moved: fetch the new addresses before evaluating
            return self.publish(self.seq + 1)
        self.rc.do_frame()
        self.frames += 1
        for etype, eid, points, text in self.rc.events():
            if etype == 1 and eid >= WARNING_ID:
                log(f"Note from RetroAchievements: {text}")
            elif etype == 1:
                log(f"*** Achievement unlocked: {text} ({points} points)")
                self.unlocks.append((eid, text.split(" - ")[0]))
            elif etype == 16:
                log(f"Server error: {text}")
            elif etype == 15:
                log("*** Set mastered!")
        if self.unlocks:
            eid, title = self.unlocks.pop(0)
            t = title.encode("utf-8")[:120]
            return esp_header(self.status, EVT_ACHIEVEMENT, len(self.unlocks), struct.pack(">IB", eid, len(t)) + t)
        return esp_header(self.status)


# ---- commands ----------------------------------------------------------------------------------
def signed_in_rc(settings: dict) -> RC | None:
    rc = RC()
    user, token = settings.get("username"), settings.get("token")
    if not user or not token:
        log("Not signed in. Run: python wiira.py login")
        return None
    r, err = rc.login_token(user, token)
    if r != 0:
        log(f"RetroAchievements sign-in failed: {err} ({r}). Run: python wiira.py login")
        return None
    log(f"Signed in to RetroAchievements as {rc.user()[0]} (casual mode)")
    return rc


def cmd_login() -> int:
    s = load_settings()
    user = input("RetroAchievements username: ").strip()
    password = getpass.getpass("Password (not saved): ")
    rc = RC()
    r, err = rc.login_password(user, password)
    if r != 0:
        print(f"Sign-in failed: {err} ({r})")
        return 1
    name, token = rc.user()
    s["username"], s["token"] = user, token
    save_settings(s)
    print(f"Signed in as {name}. Saved a login token in {SETTINGS}")
    return 0


def cmd_add_game(gid: str, md5: str) -> int:
    if len(gid) != 6 or len(md5) != 32:
        print("usage: python wiira.py add-game GAMEID HASH   (6-character game ID, 32-character hash)")
        return 2
    s = load_settings()
    s.setdefault("games", {})[gid.upper()] = md5.lower()
    save_settings(s)
    print(f"{gid.upper()} -> {md5.lower()}")
    return 0


def cmd_hash(path: str) -> int:
    h = RC().hash_file(path)
    print(h or "could not hash that file (a Wii .iso is needed; .wbfs isn't supported)")
    return 0 if h else 1


def cmd_run(ip: str | None, interactive: bool = False) -> int:
    open_log()
    settings = load_settings()
    settings["_interactive"] = interactive
    rc = signed_in_rc(settings)
    if not rc:
        return 1
    settings.pop("_loaded_id", None)
    log("Looking for the Wii (start a game with the RA-WiiFi cIOS)...")
    refused_since = 0.0
    while True:
        target = ip
        if not target:
            found = discover(also=tuple(x for x in [settings.get("last_ip")] if x))
            if not found:
                rc.pump()
                rc.idle()
                continue
            target = found[0][0]
        try:
            sock = socket.create_connection((target, TCP_PORT), timeout=3)
        except OSError:
            now = time.monotonic()
            if not refused_since:
                refused_since = now
            elif refused_since > 0 and now - refused_since > 10:
                log(f"Found the Wii at {target}, but it isn't taking a connection yet; "
                    "its Wi-Fi is probably recovering (usually within 1-3 minutes)")
                refused_since = -1.0   # said once until the next connection
            rc.pump()
            rc.idle()
            time.sleep(1)
            continue
        refused_since = 0.0
        sock.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
        if settings.get("last_ip") != target:
            settings["last_ip"] = target
            save_settings(settings)
        log(f"Connected to the Wii at {target}")
        try:
            Session(rc, Link(sock), settings).run()
        except (ConnectionError, OSError) as e:
            log(f"Lost the Wii ({e}); reconnecting")
        finally:
            sock.close()
        time.sleep(1)


def interactive() -> int:
    """Double-clicked: sign in if needed, then run; keep the window open on the way out."""
    print(f"RA-WiiFi {VERSION}: RetroAchievements for your Wii over Wi-Fi (casual mode)\n")
    try:
        while not load_settings().get("token"):
            print("First, sign in to RetroAchievements (only a login token is kept).")
            cmd_login()
            print()
        return cmd_run(None, interactive=True)
    except KeyboardInterrupt:
        return 0
    except Exception as e:   # show it rather than closing the window
        print(f"\nError: {e}")
        input("Press Enter to close.")
        return 1


def drop_hash(path: str) -> int:
    """An .iso dropped on the exe: print its hash and offer to save it under a game ID."""
    print(f"Hashing {path} ...")
    h = RC().hash_file(path)
    if not h:
        print("Couldn't hash that file (a Wii .iso is needed; .wbfs isn't supported).")
    else:
        print(f"RetroAchievements hash: {h}")
        gid = input("Game ID to save it under (6 characters, e.g. SSPE52; Enter to skip): ").strip().upper()
        if len(gid) == 6:
            cmd_add_game(gid, h)
    input("Press Enter to close.")
    return 0


def main(argv: list[str]) -> int:
    migrate_appdir()
    if not argv:
        return interactive()
    if len(argv) == 1 and os.path.isfile(argv[0]):
        return drop_hash(argv[0])
    if argv[0] in ("-h", "--help", "help"):
        print(__doc__)
        return 0
    if argv[0] == "login":
        return cmd_login()
    if argv[0] == "add-game" and len(argv) == 3:
        return cmd_add_game(argv[1], argv[2])
    if argv[0] == "hash" and len(argv) == 2:
        return cmd_hash(argv[1])
    if argv[0] == "run":
        ip = argv[argv.index("--ip") + 1] if "--ip" in argv else None
        try:
            return cmd_run(ip)
        except KeyboardInterrupt:
            return 0
    print(__doc__)
    return 2


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
