"""RA-WiiFi: RetroAchievements for a real Wii over Wi-Fi (prototype).

The Wii runs the wii-ra-adapter RA module with a Wi-Fi link (RAWIFI.app in a cIOS). This app is
the other end, in place of the adapter's ESP32 board: it logs in to RetroAchievements, loads the
game's achievements with rcheevos (wiira_rc.dll), tells the Wii which memory to send, and
evaluates every snapshot it sends. Casual (softcore) mode only.

Double-click RA-WiiFi.exe (or run "python wiira.py" with no arguments): it signs you in the first
time, then tracks achievements. The Wii sends the game's hash (made by the RA-WiiFi app on it); if
it has none, the app asks for one. Drop a Wii .iso onto RA-WiiFi.exe to print its hash.

usage:
  python wiira.py login                    sign in once (saves a token, not your password)
  python wiira.py add-game GAMEID HASH     which RetroAchievements hash a game ID uses
  python wiira.py hash FILE.iso            print a Wii disc image's RetroAchievements hash
  python wiira.py run [--ip ADDRESS]       find the Wii (or use ADDRESS) and track achievements
"""
from __future__ import annotations

import ctypes as C
import getpass
import hashlib
import gzip
import http.client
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

VERSION = "1.3.0"
UDP_PORT = 47830
TCP_PORT = 47831
HERE = Path(__file__).resolve().parent
RES = Path(getattr(sys, "_MEIPASS", HERE))   # where wiira_rc.dll is (inside RA-WiiFi.exe when built)
APPDIR = Path(os.environ.get("APPDATA", str(Path.home()))) / "RA-WiiFi"
OLD_APPDIR = APPDIR.parent / "WiiRA"   # before the rename: settings and logs move over once
SETTINGS = APPDIR / "settings.json"
# "RA-WiiFi-PC" keeps this version's unlocks apart from the Wii-only module's ("RA-WiiFi")
USER_AGENT = f"RA-WiiFi-PC/{VERSION} (Windows) rcheevos/12.3"

# ---- RA protocol (wii-ra-adapter main/gc_ra_protocol.h) ----------------------------------------
MAGIC_REQ, MAGIC_RESP = 0x52, 0xAE
CMD_IDENTIFY, CMD_LOAD_GAME, CMD_SNAPSHOT, CMD_POLL = 0x01, 0x02, 0x03, 0x04
CMD_GAME_RESET, CMD_STATUS, CMD_GET_WATCHLIST_CHUNK, CMD_ADDR_RESPONSE = 0x05, 0x06, 0x07, 0x08
CMD_DEBUG_LOG, CMD_RESET_CREDENTIALS, CMD_GET_CHAIN_CHUNK = 0x09, 0x0A, 0x0B
# RA-WiiFi stream (hello version 2): the Wii records every frame and sends what has piled up since
# its last batch, without waiting; the reply to a batch confirms all of it. Batch payload:
#   u32 stream_id, u32 first_seq, u16 count, then records numbered first_seq, first_seq + 1, ...
#   record: u16 length (of the rest), u8 kind, u32 frame, then by kind:
#     REC_FULL:  u16 wl_seq, u16 count, count value bytes
#     REC_DELTA: bitmap of changed bytes (bit i of byte i // 8), then the changed bytes in order
#     REC_SAME:  nothing (same values as the record before)
# Deltas are against the record before, across batches, so the app keeps the last values.
# With a read plan (hello version 4; wii_module/source/ra_plan.h) the Wii follows the pointers itself:
#     REC_PLAN_FULL, REC_PLAN: all values, or those that changed, as ra_plan.h packs them
#     REC_PLAN_PART: a piece of a frame too big for one record; the rest follow. REC_FIRST is added to the
#                    kind of each frame's first record
#     REC_STATS: u32 average and longest time to read a frame (us), u32 frames missed, u32 records lost,
#               then the longest times (us): between two frames, and waiting to send, for replies, for messages, icons;
#               then the size of the Wii's record buffer, the most in use, and the bytes a frame takes
CMD_SNAPSHOT_BATCH = 0x0C
REC_FULL, REC_DELTA, REC_SAME = 0, 1, 2
REC_PLAN_FULL, REC_PLAN, REC_PLAN_PART, REC_STATS, REC_FIRST = 3, 4, 5, 6, 0x80
PLAN_MAX = 4700     # nodes the module has room for (main.c: RP_MAX_NODES)
PLAN_CHUNK = 512
MAX_CATCH_UP = 10   # checks to run for one record when frames were missed (timers stay on time)
EVT_NONE, EVT_ACHIEVEMENT, EVT_WATCHLIST_UPDATE, EVT_WATCHLIST_APPEND = 0x00, 0x01, 0x02, 0x0B
ST_GAME_LOADED, ST_ACTIVE = 0x06, 0x07
DEVICE_ID = 0x52410001
RC_NO_GAME_LOADED = -29   # rcheevos: RetroAchievements doesn't know the hash
WARNING_ID = 101000001   # rcheevos: server notices posing as achievements (never submitted)
CHUNK_ADDRS = 1024
MAX_WATCH = 6144
MAX_APPEND = 500   # addresses that fit in one reply (the module's reply buffer is 2 KB)
PHASE_B = (CMD_SNAPSHOT, CMD_ADDR_RESPONSE, CMD_SNAPSHOT_BATCH)   # replies without the write-phase pad

# Game ID -> hash, from wii-ra-adapter's main/wii_game_hashes.h (only entries with a real hash).
KNOWN_GAMES = {
    "RMGE01": "4e0d0d2f2c5d3c13d758b027bbcc059f",  # Super Mario Galaxy (USA)
    "SUKE01": "ad50325115bee56a6ec875fed32aa711",  # Kirby's Return to Dream Land (USA)
}

_log_file = None
notify = lambda what, **more: None   # noqa: E731  (the window, gui.py, listens here)


def log(msg: str) -> None:
    line = time.strftime("%H:%M:%S ") + msg
    if sys.stdout:
        print(line, flush=True)
    notify("log", text=line)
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


def unzip(r) -> bytes:
    body = r.read()
    return gzip.decompress(body) if (r.headers.get("Content-Encoding") or "") == "gzip" else body


def http_call(url: str, post: bytes | None, content_type: str | None) -> tuple[int, bytes]:
    req = urllib.request.Request(url, data=post, headers={"User-Agent": USER_AGENT, "Accept-Encoding": "gzip"})
    if post is not None:
        req.add_header("Content-Type", content_type or "application/x-www-form-urlencoded")
    try:
        with urllib.request.urlopen(req, timeout=30) as r:
            return r.status, unzip(r)
    except urllib.error.HTTPError as e:
        return e.code, unzip(e)
    except (urllib.error.URLError, OSError, EOFError, zlib.error, http.client.HTTPException):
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
        d.wiira_plan_build.argtypes = [C.c_void_p]
        d.wiira_plan_game.argtypes = [C.c_char_p]
        d.wiira_plan_why.restype = C.c_char_p
        d.wiira_plan_nodes.argtypes = [C.c_uint32, C.c_uint32, C.c_char_p]
        d.wiira_plan_apply.argtypes = [C.c_char_p, C.c_uint32, C.c_int]
        d.wiira_install_events.argtypes = [C.c_void_p]
        for name in ("rc_client_do_frame", "rc_client_idle", "rc_client_unload_game", "rc_client_reset"):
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

    def cache_keep(self, addrs: list[int]) -> None:
        self.dll.wiira_cache_keep((C.c_uint32 * len(addrs))(*addrs), len(addrs))

    def plan(self, game_id: str = "") -> bytes:
        """The read plan of the loaded game (8 bytes a node), or b"" if it can't have one. With the game's ID,
        without what only the game's versions for other regions need."""
        self.dll.wiira_plan_game(game_id.encode("ascii", "replace"))
        n = self.dll.wiira_plan_build(self.client)
        if not 0 < n <= PLAN_MAX:
            why = self.dll.wiira_plan_why().decode() or (f"{n} reads" if n else "nothing to read")
            log(f"No read plan for this game ({why}): the Wii reads from a list of addresses instead")
            return b""
        out = C.create_string_buffer(8 * n)
        self.dll.wiira_plan_nodes(0, n, out)
        return out.raw

    def plan_apply(self, record: bytes, full: bool) -> int:
        """1: the frame can be checked, 2: it can't (the game changed a pointer while the Wii was
        reading), 0: a full record is needed."""
        return self.dll.wiira_plan_apply(record, len(record), 1 if full else 0)

    def plan_torn(self) -> tuple[int, int]:
        a, n = C.c_uint32(), C.c_uint32()
        self.dll.wiira_plan_torn(C.byref(a), C.byref(n))
        return a.value, n.value

    def cache_reset(self) -> None:
        self.dll.wiira_cache_reset()

    def do_frame(self) -> None:
        self.dll.rc_client_do_frame(self.client)

    def reset(self) -> None:
        """The game was started again: progress inside achievements starts over, as in an emulator."""
        self.dll.rc_client_reset(self.client)
        self.cache_reset()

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
        self.heard = time.monotonic()    # when the Wii last sent something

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
            self.heard = time.monotonic()


def esp_header(status: int, evt: int = EVT_NONE, count: int = 0, data: bytes = b"") -> bytes:
    return struct.pack(">BBBBH", MAGIC_RESP, status, evt, count, len(data)) + data


class StallWatch(threading.Thread):
    """Finds out what a silence is. The Wii sends several times a second; when nothing arrives for a
    while, this asks three things over and over until it does: the Wii itself (ping), the module on
    it (the discovery question) and the router (ping). The log then shows who answered when:
    - the Wii answers but no data comes: its Wi-Fi works, and its TCP is waiting to send again
    - the Wii doesn't answer, the router does: the Wii's Wi-Fi is down
    - the router doesn't answer either: it's this PC's network."""
    QUIET = 0.7          # seconds without data that count as a stall
    STEP = 0.25          # one mark in the log

    def __init__(self, link: Link, ip: str) -> None:
        super().__init__(daemon=True)
        self.link, self.ip, self.over = link, ip, False

    def stop(self) -> None:
        self.over = True

    def run(self) -> None:
        try:
            while not self.over:
                time.sleep(0.05)
                start = self.link.heard
                if time.monotonic() - start > self.QUIET:
                    self.stall(start)
        except Exception as e:           # (only a diagnosis: never in the way of the game)
            log(f"Stall watch stopped: {e!r}")

    def stall(self, start: float) -> None:
        tcp = tcp_info(self.link.sock)
        asked: dict[str, list[tuple[float, bool]]] = {"Wii": [], "module": [], "router": []}
        router = default_router()
        asks = {"Wii": lambda: ping(self.ip), "module": lambda: ask_module(self.ip),
                "router": lambda: bool(router) and ping(router)}

        def going() -> bool:
            return not self.over and self.link.heard == start

        def worker(name: str) -> None:
            while going():
                t = time.monotonic()
                try:
                    ok = asks[name]()
                except OSError:
                    ok = False
                asked[name].append((t - start, ok))
                time.sleep(max(0.0, 0.1 - (time.monotonic() - t)))

        threads = [threading.Thread(target=worker, args=(n,), daemon=True) for n in asks]
        for t in threads:
            t.start()
        for t in threads:
            t.join()
        end = self.link.heard if self.link.heard != start else time.monotonic()
        marks = []
        for name, got in asked.items():
            line = ""
            for i in range(int((end - start) / self.STEP) + 1):
                here = [ok for t, ok in got if i * self.STEP <= t < (i + 1) * self.STEP]
                line += "#" if any(here) else "." if here else " "
            marks.append(f"{name} [{line.rstrip()}]")
        now = tcp_info(self.link.sock)
        extra = ""
        if tcp and now:
            extra = f"; out of order {now[0] - tcp[0]}, sent again by the PC {now[1] - tcp[1]} bytes"
        log(f"Stall: nothing from the Wii for {end - start:.1f} s{'' if self.link.heard != start else ' (connection over)'}. "
            f"Answers (# yes, . no, {self.STEP} s each): " + " ".join(marks) + extra)


def ping(ip: str, wait_ms: int = 400) -> bool:
    if os.name != "nt":
        return False
    d = C.WinDLL("iphlpapi")
    d.IcmpCreateFile.restype = C.c_void_p
    h = C.c_void_p(d.IcmpCreateFile())
    if h.value in (None, C.c_void_p(-1).value):
        return False
    try:
        out = C.create_string_buffer(256)
        n = d.IcmpSendEcho(h, C.c_uint32(struct.unpack("<I", socket.inet_aton(ip))[0]), b"RA-WiiFi", C.c_uint16(8),
                           None, out, C.c_uint32(256), C.c_uint32(wait_ms))
        return bool(n) and struct.unpack_from("<I", out, 4)[0] == 0   # IP_SUCCESS
    finally:
        d.IcmpCloseHandle(h)


def ask_module(ip: str, wait: float = 0.4) -> bool:
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as s:
        s.settimeout(wait)
        s.sendto(b"WIIRA?", (ip, UDP_PORT))
        return s.recvfrom(64)[0].startswith(b"WIIRA!")


def default_router() -> str:
    if os.name != "nt":
        return ""
    row = (C.c_uint32 * 14)()            # MIB_IPFORWARDROW: [3] = the next hop (nothing is sent)
    if C.WinDLL("iphlpapi").GetBestRoute(C.c_uint32(0x08080808), C.c_uint32(0), row):
        return ""
    return socket.inet_ntoa(struct.pack("<I", row[3]))


def tcp_info(sock: socket.socket) -> tuple[int, int] | None:
    """(bytes that arrived out of order, bytes sent again) on this connection so far."""
    if os.name != "nt":
        return None
    try:
        version, out, got = C.c_uint32(0), C.create_string_buffer(136), C.c_uint32()
        r = C.WinDLL("ws2_32").WSAIoctl(C.c_size_t(sock.fileno()), C.c_uint32(0xD8000027), C.byref(version), C.c_uint32(4),
                                       out, C.c_uint32(136), C.byref(got), None, None)
        if r or got.value < 80:
            return None
        return struct.unpack_from("<II", out, 64)   # TCP_INFO_v0: BytesReordered, BytesRetrans
    except (OSError, ValueError):
        return None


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
        self.stream: dict | None = None  # stream state (hello version 2), kept across reconnects
        self.last_frame: int | None = None
        self.wii_hash = ""               # from the hasher app's table on the Wii (hello version 3)
        self.version = 1
        self.gamecube = False
        self.gid = ""
        self.plan = b""                  # the read plan (hello version 4), b"" = the watchlist
        self.parts = b""                 # the pieces so far of the frame being received
        self.missed = 0                  # frames the Wii didn't record
        self.torn = self.torn_told = 0   # frames that weren't whole (check_plan)
        self.last_seen: int | None = None

    # watchlist
    def grow(self, pend: list[tuple[int, int]]) -> int:
        added = 0
        for addr, size in pend:
            for a in range(addr, addr + max(1, size)):
                if a not in self.wl_set and len(self.wl) < MAX_WATCH:
                    self.wl.append(a)
                    self.wl_set.add(a)
                    added += 1
        return added

    def trim(self, pend: list[tuple[int, int]]) -> bool:
        """The list only ever grows as pointers move. Before it gets full, start it over from what
        is read now. True if that made room."""
        if len(self.wl) + sum(max(1, s) for _, s in pend) <= MAX_WATCH:
            return False
        before = len(self.wl)
        self.wl, self.wl_set = [], set()
        self.grow(self.rc.addresses())
        self.grow(pend)
        self.rc.cache_keep(self.wl)
        if len(self.wl) >= MAX_WATCH and not self.settings.get("_full"):
            self.settings["_full"] = True
            log(f"Warning: the watchlist is full ({MAX_WATCH} bytes); some achievements may not work")
        log(f"Dropped old addresses from the watchlist: {before} -> {len(self.wl)} bytes")
        return True

    def handshake(self) -> bool:
        hello = self.link.recv(15)
        if not hello or hello[:4] != b"WRA1" or len(hello) < 10:
            log("The Wii didn't say hello; is it running the RA-WiiFi module?")
            return False
        gid = self.gid = hello[4:10].decode("ascii", "replace")
        self.version = version = hello[10] if len(hello) > 10 else 1
        if version >= 3 and len(hello) >= 44:
            self.wii_hash = hello[12:44].decode("ascii", "replace").lower()
        self.gamecube = len(hello) >= 46 and hello[44:45] == b"G"   # Nintendont with the Wi-Fi link
        log(f"Wii connected, {'GameCube ' if self.gamecube else ''}game ID {gid}")
        if self.gamecube and hello[45]:
            # The game is starting (not a dropped connection): nothing carries over from before.
            self.settings.pop("_stream", None)
            if gid == self.settings.get("_loaded_id"):
                self.rc.reset()
        if self.wii_hash and self.wii_hash != self.settings.get("_loaded_md5"):
            self.settings.pop("_loaded_id", None)   # another version of the game
        st = self.settings.get("_stream")
        if version >= 2 and st and st["game"] == gid and gid == self.settings.get("_loaded_id"):
            # The same game after a dropped connection: carry on where the stream left off, with the
            # same watchlist, so the frames the Wii kept during the gap can still be checked.
            self.game_id = gid
            self.stream = st
            self.wl, self.wl_set = st["wl"], st["wl_set"]
            self.published, self.seq = st["published"], st["seq"]
            self.plan, self.parts = st["plan"], st["parts"]
            self.last_frame = self.last_seen = st["frame"]
            log(f"Picking up the stream after frame record {st['last_seq']}")
            self.ready(st["id"], st["last_seq"])
            return True
        if gid != self.settings.get("_loaded_id") and not self.load(gid):
            return False
        self.game_id = gid
        self.rc.cache_reset()
        self.plan = self.rc.plan(gid) if version >= 4 and not self.gamecube else b""
        if self.plan:
            out = self.rc.dll.wiira_plan_left_out()
            log(f"The Wii reads {len(self.plan) // 8} places in its memory every frame"
                + (f" ({out} values for other versions of the game left out)" if out else ""))
        else:
            self.grow(self.rc.addresses())   # the fixed addresses and each pointer chain's root;
            self.grow(self.rc.pending())     # the rest of the chains resolve as frames arrive
            log(f"Watching {len(self.wl)} bytes of Wii memory to start with")
        self.published = list(self.wl)
        self.seq = 0
        if version >= 2:
            self.stream = {"game": gid, "id": 0, "last_seq": 0, "vals": None, "wl_seq": 0, "frame": None,
                           "plan": self.plan, "parts": b""}
            self.save_stream()
            self.settings["_stream"] = self.stream
            self.ready(0, 0)
        else:
            self.settings.pop("_stream", None)
            self.link.send(b"RDY1")
        return True

    def ready(self, stream: int, last_seq: int) -> None:
        msg = b"RDY2" + struct.pack(">II", stream, last_seq)
        if self.version >= 4:
            msg += struct.pack(">II", len(self.plan) // 8, zlib.crc32(self.plan))
        self.link.send(msg)

    def start_over(self) -> bytes | None:
        """The Wii started the same game again (a new stream): start the achievements over too."""
        log("The game was started again")
        self.rc.reset()
        if self.plan:
            self.last_frame = self.last_seen = None
            self.parts = b""
            return None
        self.wl, self.wl_set = [], set()
        self.grow(self.rc.addresses())
        self.grow(self.rc.pending())
        self.last_frame = None
        return self.publish(self.seq + 1)

    def nothing(self) -> None:
        """No achievements for this game: say so once, and wait until the Wii goes away."""
        self.link.send(b"NON1")
        self.settings.pop("_retry", None)
        while self.link.recv(1) is None and not self.settings.get("_retry") and not self.settings.get("_stop"):
            self.rc.pump()
            self.rc.idle()

    def save_stream(self) -> None:
        if self.stream is not None:
            self.stream.update(wl=self.wl, wl_set=self.wl_set, published=self.published, seq=self.seq,
                               parts=self.parts, frame=self.last_frame)

    def load(self, gid: str) -> bool:
        """Load the game's achievements. The Wii's own hash is the one to use: it was made from the
        very game being played. Without one, a saved hash, or ask (again while the hash is unknown
        or loads no achievements)."""
        ask = self.settings.get("_interactive") and not self.wii_hash
        md5 = self.wii_hash or self.settings.get("games", {}).get(gid) or KNOWN_GAMES.get(gid)
        if self.version >= 3 and not self.wii_hash:
            log(f"The Wii has no hash for {gid}. Open the RA-WiiFi app on it (Tools, Hash new games), "
                "then start the game again")
        while True:
            if not md5 and ask and self.settings.get("_skipped") != gid:
                md5 = ask_hash(gid)
                if md5:
                    self.settings.setdefault("games", {})[gid] = md5
                    save_settings(self.settings)
                else:
                    self.settings["_skipped"] = gid   # don't ask again on every reconnect
            if not md5:
                log(f"No RetroAchievements hash known for {gid}. Add it with: RA-WiiFi.exe add-game {gid} <hash>")
                return self.give_up(b"unknown game")
            log(f"Loading achievements for {gid} ({md5})...")
            r, err = self.rc.load_game(md5)
            if r != 0:
                log(f"Could not load the game: {err} ({r})")
                if r == RC_NO_GAME_LOADED and not ask:
                    return self.give_up(err.encode()[:200])   # RetroAchievements doesn't know it
                if not ask:
                    self.link.send(b"ERR1" + err.encode()[:200])   # (the network: tried again)
                    return False
                md5 = ""
                continue
            gid_ra, title = self.rc.game()
            s = self.rc.summary()
            if s.num_core == 0:
                log(f"RetroAchievements has no achievements for that hash ({title}). If it says "
                    "'Unsupported Game Version', that version of the game hasn't been tested with the "
                    "set: the game's 'Supported Game Files' page lists the versions that work.")
                if ask:
                    md5 = ""
                    continue
                if self.version >= 3:
                    return self.give_up(b"no achievements")
            else:
                log(f"{title} (RA game {gid_ra}): {s.num_unlocked}/{s.num_core} achievements unlocked"
                    + (f", {s.num_unsupported} unsupported" if s.num_unsupported else ""))
            self.settings["_loaded_id"] = gid
            self.settings["_loaded_md5"] = md5
            self.settings.pop("_cheats", None)   # a new game: checked afresh
            self.settings.pop("_full", None)
            return True

    def give_up(self, why: bytes) -> bool:
        notify("nothing", game=self.gid, md5=self.wii_hash, why=why.decode("utf-8", "replace"))
        if self.version >= 3:
            self.nothing()
        else:
            self.link.send(b"ERR1" + why)
        return False

    def run(self) -> None:
        if not self.handshake():
            return
        num, title = self.rc.game()
        s = self.rc.summary()
        notify("playing", gamecube=self.gamecube, game=self.gid, id=num, title=title, total=s.num_core, got=s.num_unlocked)
        while not self.settings.get("_stop"):
            req = self.link.recv(30)
            self.rc.pump()
            if req is None:
                # The module sends all the time: it's gone (switched off, or another game started).
                raise ConnectionError("nothing for 30 s")
            self.link.send(self.answer(req))
            if time.monotonic() - self.last_report > 60:
                self.last_report = time.monotonic()
                if self.plan:
                    stray = self.rc.dll.wiira_stray_reads()
                    log(f"{self.frames} frames checked in the last minute, {self.missed + self.deferred} missed"
                        + (f", {self.torn} set aside" if self.torn else "")
                        + (f"; {stray} reads outside the plan" if stray else ""))
                else:
                    log(f"{self.frames} frames checked in the last minute ({self.deferred} waiting for memory); "
                        f"watching {len(self.wl)} bytes")
                self.frames = self.deferred = self.missed = self.torn = 0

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
            part = self.plan[8 * PLAN_CHUNK * idx:8 * PLAN_CHUNK * (idx + 1)]
            total = len(self.plan) // 8
            body = esp_header(self.status, data=struct.pack(
                ">HHHBB", idx, len(part) // 8, total, int(PLAN_CHUNK * (idx + 1) >= total), 0) + part)
            return pad + body + struct.pack(">I", zlib.crc32(body))
        if cmd == CMD_SNAPSHOT:
            return self.snapshot(req)
        if cmd == CMD_SNAPSHOT_BATCH:
            return self.batch(req)
        if cmd == CMD_DEBUG_LOG:
            n = req[4] if len(req) > 4 else 0
            text = req[5:5 + n].decode("ascii", "replace")
            if text.startswith("CHEATS"):
                self.cheats_found()
            else:
                log("Wii: " + text)
            return b"\xff" * 4 + esp_header(self.status, data=struct.pack(">I", DEVICE_ID))
        if cmd == CMD_GAME_RESET:
            log("The game was reset")
        return pad + esp_header(self.status)

    def cheats_found(self) -> None:
        """The module found Gecko codes besides its frame counter (cheat_scan.h): hardcore goes
        off for the rest of the session, as emulators do. Casual unlocks carry on."""
        if self.settings.get("_cheats"):
            return
        self.settings["_cheats"] = True
        self.rc.dll.rc_client_set_hardcore_enabled(self.rc.client, 0)
        log("Cheat codes detected on the Wii (USB Loader GX's Ocarina codes). Hardcore mode is off "
            "for this session; casual achievements still count.")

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
        self.save_stream()
        n = len(self.published)
        notify = struct.pack(">HHH", n, max(1, (n + CHUNK_ADDRS - 1) // CHUNK_ADDRS), self.seq)
        return esp_header(self.status, EVT_WATCHLIST_UPDATE, 0, notify)

    def update(self, pend: list[tuple[int, int]]) -> bytes | None:
        """rcheevos needs these addresses too. The reply that gets them to the Wii, or None if they
        are all watched already. A few go in the reply itself, so the Wii reads them from its next
        frame on; for more it fetches the whole list."""
        if self.trim(pend):
            return self.publish(self.seq + 1)
        n = len(self.wl)
        if not self.grow(pend):
            return None
        new = self.wl[n:]
        if self.version < 2 or len(new) > MAX_APPEND or self.published != self.wl[:n]:
            return self.publish(self.seq + 1)
        self.seq = (self.seq + 1) & 0xFFFF
        self.published = list(self.wl)
        self.update_at = time.monotonic()
        self.save_stream()
        return esp_header(self.status, EVT_WATCHLIST_APPEND, 0,
                          struct.pack(f">HH{len(new)}I", self.seq, len(new), *new))

    def snapshot(self, req: bytes) -> bytes:
        if len(req) < 20:
            return esp_header(self.status)
        frame, count, wl_seq = struct.unpack(">IHH", req[4:12])
        values = req[20:20 + count]
        if len(values) != count:
            values = b""   # (short request: treated as a list mismatch)
        rep = self.check(frame, wl_seq, values, catch_up=self.gamecube)
        return rep if rep is not None else self.reply()

    def check(self, frame: int, wl_seq: int, values: bytes, catch_up: bool = True) -> bytes | None:
        """Check one frame's memory. Returns a reply that has to go out now (the Wii must fetch a
        new watchlist first), else None."""
        if wl_seq != self.seq or len(values) != len(self.published):
            # The Wii's list isn't ours (a reconnect, or a refetch still going): ask for ours.
            self.deferred += 1
            if not self.update_at or time.monotonic() - self.update_at > 3:
                return self.publish(wl_seq + 1)
            return None
        self.update_at = 0.0
        self.status = ST_ACTIVE
        self.rc.cache_put(self.published, values)
        out = self.update(self.rc.pending())
        if out is not None:
            self.deferred += 1   # a pointer moved: get the new addresses before evaluating
            return out
        n = 1
        if catch_up and self.last_frame is not None and 0 < frame - self.last_frame:
            n = min(frame - self.last_frame, MAX_CATCH_UP)   # frames the Wii missed: keep timers on time
        self.last_frame = frame
        for _ in range(n):
            self.rc.do_frame()
        self.frames += 1
        self.take_events()
        return None

    def check_plan(self, frame: int, kind: int, record: bytes) -> bool:
        """One frame recorded with the read plan. False: it doesn't fit, a full record is needed."""
        state = self.rc.plan_apply(record, kind == REC_PLAN_FULL)
        if not state:
            self.deferred += 1
            return False
        self.update_at = 0.0
        self.status = ST_ACTIVE
        if self.last_seen is not None and 0 < frame - self.last_seen:
            self.missed += min(frame - self.last_seen - 1, 3600)
        self.last_seen = frame
        if state == 2:
            self.torn += 1
            if self.torn_told < 10:
                self.torn_told += 1
                a, node = self.rc.plan_torn()
                log(f"Frame {frame} set aside: the game's memory changed while it was read "
                    f"({a:08x}, place {node})")
            return True
        n = 1
        if self.last_frame is not None and 0 < frame - self.last_frame:
            n = min(frame - self.last_frame, MAX_CATCH_UP)   # frames missed or set aside: keep timers on time
        self.last_frame = frame
        for _ in range(n):
            self.rc.do_frame()
        self.frames += 1
        self.take_events()
        return True

    def batch(self, req: bytes) -> bytes:
        """A batch of frame records (see CMD_SNAPSHOT_BATCH): every record is decoded, so the
        values stay in step with the Wii's; records are checked until one needs a reply."""
        st = self.stream
        if st is None or len(req) < 14:
            return self.reply()
        sid, first, n = struct.unpack(">IIH", req[4:14])
        out = None
        if sid != st["id"]:
            again = st["id"] != 0
            st.update(id=sid, last_seq=0, vals=None)   # a new stream (the module started again)
            if again:
                out = self.start_over()
        off = 14
        for i in range(n):
            if off + 2 > len(req):
                break
            ln = struct.unpack(">H", req[off:off + 2])[0]
            rec = req[off + 2:off + 2 + ln]
            off += 2 + ln
            seq = first + i
            if seq <= st["last_seq"] or len(rec) < 5:
                continue   # (already checked: a batch sent again after a lost reply)
            kind = rec[0]
            frame = struct.unpack(">I", rec[1:5])[0]
            if kind == REC_STATS:
                st["last_seq"] = seq
                if len(rec) >= 21:
                    avg, top, gone, lost = struct.unpack(">4I", rec[5:21])
                    log(f"Wii: reads a frame in {avg / 1000:.1f} ms (at most {top / 1000:.1f}), "
                        f"{gone} frames missed, {lost} records lost")
                if len(rec) >= 41:
                    w = [round(x / 1000) for x in struct.unpack(">5I", rec[21:41])]
                    log(f"Wii: longest gap between frames {w[0]} ms; longest waits: sending {w[1]} ms, "
                        f"replies {w[2]} ms, messages {w[3]} ms, icons {w[4]} ms")
                if len(rec) >= 53:
                    size, peak, per = struct.unpack(">3I", rec[41:53])
                    log(f"Wii: {per} bytes a frame; at most {peak // 1024} of {size // 1024} KB waiting to be sent")
                continue
            if kind & 0x7F in (REC_PLAN_FULL, REC_PLAN, REC_PLAN_PART):
                if kind & REC_FIRST:
                    self.parts = b""
                kind &= 0x7F
                gap = seq != st["last_seq"] + 1 and kind != REC_PLAN_FULL
                st["last_seq"] = seq
                self.parts += rec[5:]
                if kind == REC_PLAN_PART:
                    continue
                whole, self.parts = self.parts, b""
                if (gap or not self.check_plan(frame, kind, whole)) and out is None \
                        and (not self.update_at or time.monotonic() - self.update_at > 3):
                    out = self.publish(self.seq + 1)   # (makes the Wii send a full record)
                continue
            if kind == REC_FULL:
                wl_seq, count = struct.unpack(">HH", rec[5:9])
                vals = bytes(rec[9:9 + count])
            elif st["vals"] is None or seq != st["last_seq"] + 1:
                # Records are missing before this one: its values can't be rebuilt. Skip until the
                # next full record, and ask for one (a refetch makes the Wii send it).
                st["vals"] = None
                st["last_seq"] = seq
                self.deferred += 1
                if out is None and (not self.update_at or time.monotonic() - self.update_at > 3):
                    out = self.publish(self.seq + 1)
                continue
            elif kind == REC_DELTA:
                wl_seq, cur = st["wl_seq"], st["vals"]
                nb = (len(cur) + 7) // 8
                bm, changed = rec[5:5 + nb], rec[5 + nb:]
                vals = bytearray(cur)
                j = 0
                for k in range(len(cur)):
                    if bm[k >> 3] & (1 << (k & 7)):
                        vals[k] = changed[j]
                        j += 1
                vals = bytes(vals)
            else:
                wl_seq, vals = st["wl_seq"], st["vals"]
            st.update(vals=vals, wl_seq=wl_seq, last_seq=seq)
            if out is None:
                out = self.check(frame, wl_seq, vals)   # (addresses added: the rest wait for them)
            else:
                self.deferred += 1   # after a refetch request: these use the old list
        self.save_stream()
        return out if out is not None else self.reply()

    def take_events(self) -> None:
        for etype, eid, points, text in self.rc.events():
            if etype == 1 and eid >= WARNING_ID:
                log(f"Note from RetroAchievements: {text}")
            elif etype == 1:
                log(f"*** Achievement unlocked: {text} ({points} points)")
                self.unlocks.append((eid, text.split(" - ")[0]))
                notify("unlock", id=self.rc.game()[0], ach=eid, title=text.split(" - ")[0], points=points)
            elif etype == 16:
                log(f"Server error: {text}")
            elif etype == 15:
                log("*** Set mastered!")

    def reply(self) -> bytes:
        """The usual reply: the next unlock for the disc-slot light, else just the status."""
        if self.unlocks:
            eid, title = self.unlocks.pop(0)
            t = title.encode("utf-8")[:120]
            return esp_header(self.status, EVT_ACHIEVEMENT, len(self.unlocks), struct.pack(">IB", eid, len(t)) + t)
        if self.settings.pop("_test", None):     # Tools, "Test trophy": only the Wii hears about it
            log("Sent a test trophy to the Wii (not an unlock)")
            notify("tested")
            return esp_header(self.status, EVT_ACHIEVEMENT, 0, struct.pack(">IB", 0, 4) + b"Test")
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


def hash_game(path: str) -> tuple[str, str]:
    """A Wii .iso or .wbfs file, or a GameCube .iso: its game ID and RetroAchievements hash."""
    if not getattr(sys, "frozen", False):
        sys.path.insert(1, str(HERE.parent / "wii_hasher"))
    import wii_hash
    disc = (wii_hash.WbfsDisc if path.lower().endswith(".wbfs") else wii_hash.IsoDisc)(path)
    gid = disc.read(0, 6).decode("ascii", "replace")
    if not (gid.isalnum() and gid.isupper()):
        raise ValueError("not a Wii game")
    if disc.read(0x1C, 4) == b"\xc2\x33\x9f\x3d":
        return gid, gamecube_hash(disc.read)
    if disc.read(0x18, 4) != b"\x5d\x1c\x9e\xa3":
        raise ValueError("not a Wii or GameCube game")
    return gid, wii_hash.ra_hash(disc)


def gamecube_hash(read) -> str:
    """rcheevos' rc_hash_gamecube: the disc's header and loader, then each part of the main program."""
    body, trailer = struct.unpack(">II", read(0x2454, 8))
    h = hashlib.md5(read(0, min(0x2460 + body + trailer, 1 << 20)))
    dol = struct.unpack(">54I", read(struct.unpack(">I", read(0x420, 4))[0], 0xD8))
    for offset, size in zip(dol[:18], dol[36:]):
        if size:
            h.update(read(offset, size))
    return h.hexdigest()


def cmd_hash(path: str) -> int:
    try:
        gid, md5 = hash_game(path)
    except (OSError, ValueError, IndexError, struct.error) as e:
        print(f"could not hash that file (a Wii .iso or .wbfs, or a GameCube .iso, is needed): {e}")
        return 1
    print(f"{gid} {md5}")
    return 0


def cmd_run(ip: str | None, interactive: bool = False) -> int:
    open_log()
    settings = load_settings()
    settings["_interactive"] = interactive
    rc = signed_in_rc(settings)
    if not rc:
        return 1
    return track(rc, settings, ip)


def track(rc: RC, settings: dict, ip: str | None = None) -> int:
    """Find the Wii and follow the game on it, until settings["_stop"]."""
    settings.pop("_loaded_id", None)
    log("Looking for the Wii (start a game with the RA-WiiFi cIOS or Nintendont + RA-WiiFi)...")
    notify("looking")
    refused_since = 0.0
    while not settings.get("_stop"):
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
        except OSError as e:
            now = time.monotonic()
            if not refused_since:
                refused_since = now
            elif refused_since > 0 and now - refused_since > 10:
                log(f"Found the Wii at {target}, but it isn't taking a connection yet ({e}); "
                    "its Wi-Fi is probably recovering (usually within 1-3 minutes)")
                refused_since = -1.0   # said once until the next connection
            rc.pump()
            rc.idle()
            time.sleep(1)
            continue
        refused_since = 0.0
        sock.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
        if hasattr(socket, "SIO_KEEPALIVE_VALS"):   # notice a Wii that was switched off or reset
            sock.ioctl(socket.SIO_KEEPALIVE_VALS, (1, 10000, 2000))
        if settings.get("last_ip") != target:
            settings["last_ip"] = target
            save_settings(settings)
        settings.pop("_test", None)
        log(f"Connected to the Wii at {target}")
        notify("connected")
        try:
            link = Link(sock)
            watch = StallWatch(link, target)
            watch.start()
            Session(rc, link, settings).run()
        except (ConnectionError, OSError) as e:
            log(f"Lost the Wii ({e}); reconnecting")
        finally:
            watch.stop()
            sock.close()
        notify("looking")
        time.sleep(1)
    return 0


def window(path: str | None = None) -> int:
    """Double-clicked, or a game file dropped on the exe: the graphical app (gui.py)."""
    if os.name == "nt":                      # only one: two would take turns with the Wii
        k = C.WinDLL("kernel32", use_last_error=True)
        window.only = k.CreateMutexW(None, False, "RA-WiiFi window")
        if C.get_last_error() == 183 and not path:
            u = C.windll.user32
            u.FindWindowW.restype = C.c_void_p
            h = C.c_void_p(u.FindWindowW(None, "RA-WiiFi"))
            u.ShowWindow(h, 9)
            u.SetForegroundWindow(h)
            return 0
    import gui
    return gui.main(path)


def console() -> None:
    """The exe has no console of its own: with a command, write to the one it was started from."""
    if sys.stdout is None and os.name == "nt" and C.windll.kernel32.AttachConsole(-1):
        sys.stdout = sys.stderr = open("CONOUT$", "w", encoding="utf-8", buffering=1)
        sys.stdin = open("CONIN$", encoding="utf-8")


def main(argv: list[str]) -> int:
    migrate_appdir()
    if not argv:
        return window()
    if len(argv) == 1 and os.path.isfile(argv[0]):
        return window(argv[0])
    console()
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
    import wiira                             # (the window uses this module too: one copy)
    sys.exit(wiira.main(sys.argv[1:]))
