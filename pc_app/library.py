"""The player's Wii games and achievements, for the app's first tab: fetched from RetroAchievements
in the background and kept in %APPDATA%/RA-WiiFi/cache, so the next start shows them at once.
The same requests and rules as the Homebrew app (wii_hasher/source/ra_data.c)."""
from __future__ import annotations

import json
import re
import threading
import time
import urllib.parse
from pathlib import Path

SITE = "https://retroachievements.org/dorequest.php"
MEDIA = "https://media.retroachievements.org"
WII, GAMECUBE = 19, 16         # RetroAchievements' numbers for the consoles
CONSOLES = (WII,)              # the ones with a tab (GameCube isn't ready yet)
WARNING_ID = 101000000        # RA's "Unknown Emulator" notices, not achievements
WEEK = 7 * 86400
LOADING, OK, ERROR, SIGNED_OUT = range(4)
MAX_PICTURES = 6000           # files kept in the cache


class Library:
    """Everything here may be read from the window's thread; one worker thread fetches."""

    def __init__(self, folder: Path, http, changed) -> None:
        self.folder, self.http, self.changed = folder, http, changed
        self.lock = threading.RLock()
        self.wake = threading.Condition(self.lock)
        self.user = self.token = ""
        self.games: list[dict] = []     # {id, sys, title, icon, n, got, hard, state, ach: [...], when, checked}
        self.score: int | None = None   # all points on the RA profile, casual and hardcore; None = not known yet
        self.state = SIGNED_OUT
        self.why = ""
        self.selected = 0
        self.pictures: dict[str, bytes | None] = {}   # None = asked for, b"" = couldn't get it
        self.want: list[str] = []
        self.want_library = False
        threading.Thread(target=self._work, daemon=True).start()

    # ---- from the window
    def sign_in(self, user: str, token: str) -> None:
        with self.lock:
            self.user, self.token = user, token
            self.games, self.why, self.score = [], "", None
            self.state = LOADING if user and token else SIGNED_OUT
            if self.state == LOADING:
                self._load()
                self.want_library = True
            self.wake.notify()
        self.changed()

    def refresh(self) -> None:
        with self.lock:
            if self.state == SIGNED_OUT:
                return
            self.want_library = True
            for g in self.games:
                g["checked"] = False
                if g["state"] < 0:
                    g["state"] = 0
            for p in [p for p, d in self.pictures.items() if d == b""]:
                del self.pictures[p]
            self.wake.notify()

    def select(self, gid: int) -> None:
        with self.lock:
            if gid != self.selected:
                self.selected = gid
                self.wake.notify()

    def picture(self, path: str) -> bytes | None:
        """PNG data, or None while it isn't here ("/Badge/123.png")."""
        with self.lock:
            if path not in self.pictures and re.fullmatch(r"/(Badge|Images)/\w+\.png", path):
                self.pictures[path] = None
                self.want.append(path)
                self.wake.notify()
            return self.pictures.get(path) or None

    def of(self, system: int) -> list[dict]:
        """One console's games."""
        with self.lock:
            return [g for g in self.games if g["sys"] == system]

    def playing(self, gid: int, title: str, total: int, got: int, system: int = WII) -> None:
        """The game on the Wii: in the list even before its first unlock."""
        with self.lock:
            known = next((g for g in self.games if g["id"] == gid), None)
            if known:
                known["sys"] = system        # (an older saved copy had no consoles)
            elif gid and self.state != SIGNED_OUT:
                self.games.insert(0, dict(id=gid, sys=system, title=title, icon="", n=total, got=got, hard=0, state=0,
                                          ach=[], when=0, checked=False))
                self.want_library = self.want_library or got > 0
                self.wake.notify()
        self.changed()

    def unlocked(self, gid: int, aid: int) -> str:
        """An unlock on the Wii just now, shown without asking RA. The achievement's badge."""
        badge = ""
        with self.lock:
            for g in self.games:
                for a in g["ach"] if g["id"] == gid else ():
                    if a["id"] == aid:
                        badge = a["badge"]
                        if not a["got"]:
                            a["got"] = True
                            g["got"] += 1
                            if self.score is not None:
                                self.score += a["pts"]
                            self._save_game(g)
                            self._save_library()
        self.changed()
        return badge

    # ---- the saved copies
    def _path(self, name: str) -> Path:
        return self.folder / name

    def _read(self, name: str) -> dict:
        try:
            d = json.loads(self._path(name).read_text(encoding="utf-8"))
            return d if isinstance(d, dict) else {}
        except (OSError, ValueError):
            return {}

    def _write(self, name: str, d: dict) -> None:
        try:
            self.folder.mkdir(parents=True, exist_ok=True)
            t = self._path(name + ".new")
            t.write_text(json.dumps(d), encoding="utf-8")
            t.replace(self._path(name))
        except OSError:
            pass

    def _load(self) -> None:
        d = self._read("library.json")
        if d.get("user") != self.user:
            return
        self.score = d.get("score")
        for g in d.get("games", []):
            g.update(state=0, ach=[], when=0, checked=False)
            g.setdefault("sys", WII)           # (saved before there were GameCube games)
            s = self._read(f"game_{g['id']}.json")
            if s.get("ach") and s.get("user") == self.user:
                g.update(ach=s["ach"], when=s.get("when", 0), state=1)
            self.games.append(g)
        if self.games:
            self.state = OK

    def _save_library(self) -> None:
        keep = ("id", "sys", "title", "icon", "n", "got", "hard")
        self._write("library.json", {"user": self.user, "score": self.score, "games": [{k: g[k] for k in keep} for g in self.games]})

    def _save_game(self, g: dict) -> None:
        self._write(f"game_{g['id']}.json", {"user": self.user, "when": g["when"], "ach": g["ach"]})

    # ---- RetroAchievements
    def _ask(self, **q) -> dict:
        status, body = self.http(SITE, urllib.parse.urlencode(q).encode(), None)
        if status < 0:
            raise OSError("Couldn't reach RetroAchievements. Check the internet connection.")
        try:
            d = json.loads(body)
        except ValueError:
            d = {}
        if status in (401, 403):
            raise OSError("RetroAchievements didn't accept the sign-in. Sign in again (Tools).")
        if status != 200 or not d.get("Success"):
            raise OSError(f"RetroAchievements answered with an error (HTTP {status}).")
        return d

    def _me(self) -> dict:
        return {"u": self.user, "t": self.token}

    def _fetch_library(self) -> None:
        user = self.user
        found, system = {}, {}
        for c in CONSOLES:
            r = self._ask(r="allprogress", c=c, **self._me()).get("Response") or {}
            for k, v in r.items() if isinstance(r, dict) else ():
                if v.get("Unlocked") or v.get("UnlockedHardcore"):
                    found[int(k)], system[int(k)] = v, c
        info = {}
        ids = sorted(found)
        for i in range(0, len(ids), 100):
            for g in self._ask(r="gameinfolist", g=",".join(map(str, ids[i:i + 100])))["Response"]:
                info[int(g["ID"])] = g
        score = None
        try:                                 # the profile's total; the games don't need it
            me = self._ask(r="login2", **self._me())
            score = int(me.get("Score") or 0) + int(me.get("SoftcoreScore") or 0)
        except (OSError, ValueError, TypeError):
            pass
        with self.lock:
            if user != self.user:
                return                       # someone else signed in meanwhile
            if score is not None:
                self.score = score
            old = {g["id"]: g for g in self.games}
            new = []
            for k, v in found.items():
                g = old.get(k) or dict(id=k, state=0, ach=[], when=0, checked=False)
                g.update(sys=system[k], title=info.get(k, {}).get("Title") or f"Game {k}", icon=info.get(k, {}).get("ImageIcon") or "",
                         n=v.get("Achievements", 0), hard=v.get("UnlockedHardcore") or 0,
                         got=max(v.get("Unlocked") or 0, v.get("UnlockedHardcore") or 0))
                new.append(g)
            new.sort(key=lambda g: (-g["got"], g["title"]))
            self.games = [g for g in self.games if g["id"] not in found and not g["got"]] + new
            self.state, self.why = OK, ""
            self._save_library()

    def _fetch_game(self, g: dict) -> None:
        now = time.time()
        ach, when, icon = g["ach"], g["when"], g["icon"]
        if not ach or len(ach) != g["n"] or now - when > WEEK:
            p = self._ask(r="patch", g=g["id"], **self._me()).get("PatchData", {})
            ach = [dict(id=a["ID"], title=a.get("Title") or "", desc=a.get("Description") or "", pts=a.get("Points") or 0,
                        badge=str(a.get("BadgeName") or ""), type=a.get("Type") or "",
                        rarity=round(float(a.get("Rarity") or 0)), got=False, hard=False)
                   for a in p.get("Achievements", []) if a.get("Flags") == 3 and 0 < a["ID"] < WARNING_ID]
            when, icon = now, icon or p.get("ImageIcon") or ""
        got = set(self._ask(r="unlocks", h=0, g=g["id"], **self._me()).get("UserUnlocks", []))
        hard = set(self._ask(r="unlocks", h=1, g=g["id"], **self._me()).get("UserUnlocks", [])) if g["hard"] else set()
        with self.lock:
            for a in ach:
                a["hard"] = a["id"] in hard
                a["got"] = a["hard"] or a["id"] in got
            g.update(ach=ach, when=when, icon=icon, state=1, checked=True)
            if ach:
                g["got"] = sum(a["got"] for a in ach)
            self._save_game(g)
            self._save_library()

    def _fetch_picture(self, path: str) -> None:
        f = self.folder / "pictures" / path.strip("/").replace("/", "_")
        try:
            data = f.read_bytes()
        except OSError:
            status, data = self.http(MEDIA + path, None, None)
            if status != 200 or data[:4] != b"\x89PNG":
                data = b""
            else:
                try:
                    f.parent.mkdir(parents=True, exist_ok=True)
                    f.write_bytes(data)
                except OSError:
                    pass
        with self.lock:
            self.pictures[path] = data

    def _trim(self) -> None:
        """Oldest pictures out once there are too many."""
        try:
            fs = sorted((self.folder / "pictures").glob("*.png"), key=lambda p: p.stat().st_mtime)
            for p in fs[:max(0, len(fs) - MAX_PICTURES)]:
                p.unlink()
        except OSError:
            pass

    def _next(self):
        """The next piece of work, under the lock; None = nothing."""
        if self.state == SIGNED_OUT:
            self.want.clear()
            return None
        if self.want:                                  # what's on the screen, newest page first
            return self._fetch_picture, self.want.pop(0)
        if self.want_library:
            self.want_library = False
            return self._fetch_library, None
        todo = [g for g in self.games if not g["checked"] and g["state"] >= 0]
        if self.state == OK and todo:
            return self._fetch_game, next((g for g in todo if g["id"] == self.selected), todo[0])
        return None

    def _work(self) -> None:
        self._trim()
        while True:
            with self.lock:
                while not (job := self._next()):
                    self.wake.wait()
            fn, arg = job
            try:
                fn(arg) if arg is not None else fn()
            except (OSError, ValueError, KeyError, TypeError, AttributeError) as e:
                with self.lock:
                    if fn == self._fetch_library:
                        self.state = ERROR
                        self.why = str(e) if isinstance(e, OSError) else "RetroAchievements sent something unexpected."
                    elif fn == self._fetch_game:
                        arg["checked"] = True          # (Refresh tries again)
                        if not arg["ach"]:
                            arg["state"] = -1
            self.changed()
