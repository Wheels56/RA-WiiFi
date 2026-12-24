"""RA-WiiFi's window: the same screens as the RA-WiiFi app on the Wii (wii_hasher/source/ui.c),
drawn with Pillow at the window's own size, with a mouse and a keyboard. The tracker (wiira.py) runs
in a thread of its own and reports here."""
from __future__ import annotations

import ctypes
import io
import os
import queue
import sys
import threading
import time
import tkinter as tk
from tkinter import filedialog

from PIL import Image, ImageDraw, ImageFont, ImageOps, ImageTk

import library
import wiira

# RetroAchievements' own dark theme, as in ui.c
BG, BAR, BOX, ROW, PICKED = "#1A1A1A", "#161616", "#232323", "#1D1D1D", "#2A2A2A"
TRACK, HEADING, TEXT, DIM = "#0F0F0F", "#EEEEEE", "#C8C8C8", "#B4B4B4"
LINK, GOLD, FILL, EDGE = "#60A5FA", "#E0A800", "#CC9900", "#5A5A5A"
GREEN = "#4ADE80"
SMALL, NORMAL, BOLD, TITLE, KEY = (15, 400), (16, 400), (16, 600), (20, 700), (15, 700)
SIDE, TOP, BODY, FOOT_H = 40, 62, 78, 56
GAME_H, GAP, TOOL_H, TOOL_GAP = 77, 8, 47, 10

TOOLS = [
    ("Wii connection", "What's happening between the Wii and this PC."),
    ("Test trophy", "Shows the trophy and plays the chime in the game that's running now, so you can see and hear them "
                    "without earning anything. Nothing is unlocked, and RetroAchievements isn't told."),
    ("Hash a game file", "Works out the RetroAchievements hash of a Wii game file (.iso or .wbfs) on this PC and saves "
                         "it. You don't need this if you've hashed your games in the RA-WiiFi app on the Wii: the Wii sends its own."),
    ("Enter a hash", "Saves a hash for a game by hand: the 6-character game ID and the 32-character hash. Only used "
                     "when the Wii doesn't have its own."),
    ("Sign in", "Signs in to RetroAchievements. Your password is sent once and never saved."),
    ("Open the log folder", "Shows the folder with RA-WiiFi's logs, for when you report a problem."),
]
T_WII, T_TEST, T_HASH, T_ENTER, T_SIGN, T_LOGS = range(6)
TABS = [t for t in (("Wii", library.WII), ("GameCube", library.GAMECUBE), ("Tools", 0)) if not t[1] or t[1] in library.CONSOLES]
TOOLS_TAB = len(TABS) - 1
START = {library.WII: "Start a game on the Wii with the RA-WiiFi cIOS. It shows up here as soon as the Wii connects.",
         library.GAMECUBE: "Start a GameCube game on the Wii with RA-WiiFi's Nintendont. It shows up here as soon as the "
                           "Wii connects."}


class Pen:
    """Draws in a picture `scale` times as big as the positions given to it."""

    fonts: dict = {}
    rounds: dict = {}

    def __init__(self, w: float, h: float, scale: float) -> None:
        self.s = scale
        self.im = Image.new("RGB", (max(1, round(w * scale)), max(1, round(h * scale))), BG)
        self.d = ImageDraw.Draw(self.im)
        self.floor = None          # nothing is drawn below this (a list's half-shown row)

    def font(self, f):
        k = (f, round(f[0] * self.s * 4))
        if k not in Pen.fonts:
            t = ImageFont.truetype(str(wiira.RES / "fonts" / "InterVariable.ttf"), max(4, f[0] * self.s))
            t.set_variation_by_axes([14 if f[0] < 20 else 20, f[1]])
            Pen.fonts[k] = t
        return Pen.fonts[k]

    def px(self, *v):
        return [round(x * self.s) for x in v]

    def rect(self, x, y, w, h, c) -> None:
        x0, y0, x1, y1 = self.px(x, y, x + w, y + h)
        if x1 > x0 and y1 > y0:
            self.d.rectangle((x0, y0, x1 - 1, y1 - 1), fill=c)

    def mask(self, w, h, r) -> Image.Image:
        k = (w, h, r)
        if k not in Pen.rounds:
            if len(Pen.rounds) > 400:
                Pen.rounds.clear()
            m = Image.new("L", (w, h), 255)
            if r > 0:
                q = Image.new("L", (r * 8, r * 8), 0)
                ImageDraw.Draw(q).ellipse((0, 0, r * 16 - 1, r * 16 - 1), fill=255)
                q = q.resize((r, r), Image.BOX)
                for i, (x, y) in enumerate(((0, 0), (w - r, 0), (0, h - r), (w - r, h - r))):
                    c = ImageOps.mirror(q) if i & 1 else q
                    m.paste(ImageOps.flip(c) if i & 2 else c, (x, y))
            Pen.rounds[k] = m
        return Pen.rounds[k]

    def paste(self, what, x, y, m) -> None:
        w, h = m.size
        if self.floor is not None:
            h = min(h, round(self.floor * self.s) - y)
            if h <= 0:
                return
            m = m.crop((0, 0, w, h))
            if isinstance(what, Image.Image):
                what = what.crop((0, 0, w, h))
        self.im.paste(what, (x, y, x + w, y + h), m)

    def round(self, x, y, w, h, r, c) -> None:
        x0, y0, x1, y1 = self.px(x, y, x + w, y + h)
        if x1 > x0 and y1 > y0:
            self.paste(c, x0, y0, self.mask(x1 - x0, y1 - y0, min(round(r * self.s), (x1 - x0) // 2, (y1 - y0) // 2)))

    def framed(self, x, y, w, h, r, fill, edge, t) -> None:
        self.round(x - t, y - t, w + 2 * t, h + 2 * t, r + t, edge)
        self.round(x, y, w, h, r, fill)

    def width(self, f, s) -> float:
        return self.font(f).getlength(s) / self.s

    def line(self, f) -> int:
        return round(f[0] * 1.25)

    def text(self, x, y, f, c, s) -> float:
        asc = round(f[0] * 0.97)
        if self.floor is None or y + self.line(f) <= self.floor:
            self.d.text((x * self.s, round((y + asc + (self.line(f) - asc) / 4) * self.s)), s, font=self.font(f), fill=c, anchor="ls")
        return self.width(f, s)

    def fit(self, x, y, w, f, c, s) -> float:
        if self.width(f, s) > w:
            lo, hi = 0, len(s)
            while lo < hi:
                m = (lo + hi + 1) // 2
                lo, hi = (m, hi) if self.width(f, s[:m].rstrip() + "…") <= w else (lo, m - 1)
            s = s[:lo].rstrip() + "…"
        return self.text(x, y, f, c, s)

    def wrap(self, f, w, s) -> list[str]:
        out = []
        for p in s.split("\n"):
            l = ""
            for word in p.split(" "):
                t = f"{l} {word}" if l else word
                if self.width(f, t) <= w:
                    l = t
                    continue
                if l:
                    out.append(l)
                l = word
                while self.width(f, l) > w and len(l) > 1:       # one word longer than the line
                    n = len(l) - 1
                    while n > 1 and self.width(f, l[:n]) > w:
                        n -= 1
                    out.append(l[:n])
                    l = l[n:]
            out.append(l)
        return out

    def para(self, x, y, w, f, c, s, most=99) -> float:
        for l in self.wrap(f, w, s)[:most]:
            self.text(x, y, f, c, l)
            y += self.line(f)
        return y

    def meter(self, x, y, w, h, part, whole) -> None:
        self.round(x, y, w, h, h / 2, TRACK)
        if part > 0 and whole > 0:
            self.round(x, y, max(h, w * min(part, whole) / whole), h, h / 2, FILL)


class Gui:
    def __init__(self, root: tk.Tk | None, settings: dict, http=wiira.http_call, folder=None) -> None:
        self.root, self.settings, self.http = root, settings, http
        self.w, self.h, self.scale = 854, 480, 1.0
        self.tab = 0
        self.open = False                 # in a game's achievements
        self.games_at = {s: [0, 0] for _, s in TABS}     # each console's picked game and list position
        self.tool = self.ai = self.atop = self.filter = self.sort = self.shown = 0
        self.hits: list = []
        self.tiles: dict = {}
        self.form: dict | None = None     # a tool with something to fill in
        self.busy = ""                    # what a tool is doing
        self.result = ""                  # and what came of it
        self.lines: list[str] = []        # the log
        self.status, self.live = "Looking for the Wii", False
        self.playing: dict = {}
        self.toasts: list[dict] = []
        self.events: queue.Queue = queue.Queue()
        self.dirty = True
        self.lib = library.Library(folder or wiira.APPDIR / "cache", http, lambda: self.events.put(("draw", {})))

    # ---- the tab that's open
    @property
    def system(self) -> int:
        return TABS[self.tab][1]

    @property
    def game(self) -> int:
        return self.games_at[self.system][0]

    @game.setter
    def game(self, v) -> None:
        self.games_at[self.system][0] = v

    @property
    def top(self) -> int:
        return self.games_at[self.system][1]

    @top.setter
    def top(self, v) -> None:
        self.games_at[self.system][1] = v

    # ---- pieces
    def spot(self, x, y, w, h, kind, i=0) -> None:
        self.hits.append((x, y, w, h, kind, i))

    def picture(self, p: Pen, x, y, size, path, grey=False) -> None:
        data = self.lib.picture(path) if path else None
        n, r = max(1, round(size * p.s)), round(5 * p.s)
        if not data:
            p.round(x, y, size, size, 5, "#303030")
            return
        k = (path, n, grey)
        if k not in self.tiles:
            if len(self.tiles) > 1500:
                self.tiles.clear()
            try:
                im = Image.open(io.BytesIO(data)).convert("RGB").resize((n, n), Image.LANCZOS)
            except (OSError, ValueError):
                im = Image.new("RGB", (n, n), "#303030")
            if grey:                       # the same grey as on the Wii
                im = im.convert("L").point(lambda v: 24 + v * 110 // 256).convert("RGB")
            self.tiles[k] = im
        p.paste(self.tiles[k], *p.px(x, y), p.mask(n, n, r))

    def badge(self, p: Pen, x, y, size, a) -> None:
        if a["hard"]:
            p.round(x - 2, y - 2, size + 4, size + 4, 7, GOLD)
        self.picture(p, x, y, size, f"/Badge/{a['badge']}.png", not a["got"])

    def hint(self, p: Pen, x, key, what, do) -> float:
        y = self.h - FOOT_H
        w = p.width(KEY, key)
        b = max(26, w + 14)
        p.round(x, y + 11, b, 26, 13, "#E5E5E5")
        p.text(x + (b - w) / 2, y + 14, KEY, "#171717", key)
        end = x + b + 8 + p.text(x + b + 8, y + 14, NORMAL, TEXT, what)
        self.spot(x - 4, y + 4, end - x + 8, 40, "do", do)
        return end + 26

    def page(self, p: Pen) -> None:
        self.hits = []
        p.rect(0, 0, self.w, TOP, BAR)
        p.rect(0, self.h - FOOT_H, self.w, FOOT_H, BAR)
        x = SIDE + p.text(SIDE, 23, TITLE, HEADING, "RA-WiiFi") + 28
        for i, name in enumerate(n for n, _ in TABS):
            on = i == self.tab
            w = p.text(x, 25, BOLD if on else NORMAL, HEADING if on else TEXT, name)
            if on:
                p.rect(x, 49, w, 3, GOLD)
            self.spot(x - 10, 10, w + 20, 48, "tab", i)
            x += w + 28
        r = self.w - SIDE
        if self.lib.state == library.SIGNED_OUT:
            p.text(r - p.width(NORMAL, "Not signed in"), 25, NORMAL, TEXT, "Not signed in")
            return
        gs, t = self.lib.of(self.system), ""
        if not self.system:                    # Tools: everything on the RA profile
            if self.lib.score is not None:
                t = f"{self.lib.score} points"
        elif gs:
            t = (f"{sum(a['pts'] for g in gs for a in g['ach'] if a['got'])} {TABS[self.tab][0]} points"
                 if all(g["state"] == 1 for g in gs) else f"{sum(g['got'] for g in gs)} unlocked")
        if t:
            r -= p.width(BOLD, t)
            p.text(r, 25, BOLD, GOLD, t)
            r -= 12
        w = min(p.width(NORMAL, self.lib.user), r - x)
        if w > 30:
            p.fit(r - w, 25, w + 1, NORMAL, TEXT, self.lib.user)

    def foot_status(self, p: Pen, x) -> None:
        """Bottom right: is the Wii there?"""
        y = self.h - FOOT_H
        t, room = self.status, self.w - SIDE - x - 20
        if self.lib.state == library.ERROR and self.lib.games and not self.live:
            t = "Offline: saved copy"
        if room < 60:
            return
        w = min(p.width(NORMAL, t), room)
        p.round(self.w - SIDE - w - 18, y + 19, 10, 10, 5, GREEN if self.live else EDGE)
        p.fit(self.w - SIDE - w, y + 14, w + 1, NORMAL, TEXT, t)
        self.spot(self.w - SIDE - w - 22, y + 4, w + 24, 40, "do", "wii")

    # ---- Wii and GameCube
    def picked(self) -> dict | None:
        gs = self.lib.of(self.system)
        for g in gs:
            if g["id"] == self.game:
                return g
        if not gs:
            return None
        self.game = gs[0]["id"]
        return gs[0]

    def order(self, g) -> list[dict]:
        a = [x for x in g["ach"] if not self.open or not self.filter or (self.filter == 1) == x["got"]]
        key = (lambda x: not x["got"], lambda x: -x["pts"], lambda x: -x["rarity"])[self.sort]
        return sorted(a, key=key)

    @property
    def list_w(self) -> float:
        return min(380, 290 + max(0, self.w - 854) * 0.25)

    @property
    def body_h(self) -> float:
        return self.h - FOOT_H - 12 - BODY

    def fits(self) -> int:
        return max(1, int((self.body_h + GAP) // (GAME_H + GAP)))

    def game_list(self, p: Pen, g) -> None:
        gs, fit, w = self.lib.of(self.system), self.fits(), self.list_w
        self.top = max(0, min(self.top, len(gs) - fit))
        for i in range(self.top, min(len(gs), self.top + fit)):
            e, y = gs[i], BODY + (i - self.top) * (GAME_H + GAP)
            tx, tw = SIDE + 79, w - 90
            if e is g:
                p.framed(SIDE, y, w, GAME_H, 6, PICKED, EDGE if self.open else LINK, 2 if self.open else 3)
            else:
                p.round(SIDE, y, w, GAME_H, 6, BOX)
            self.picture(p, SIDE + 11, y + 10.5, 56, e["icon"])
            p.fit(tx, y + 9, tw, BOLD, HEADING, e["title"])
            p.meter(tx, y + 36, tw, 8, e["got"], e["n"])
            n = p.text(tx, y + 50, SMALL, DIM, f"{e['got']} of {e['n']}")
            if self.live and self.playing.get("id") == e["id"]:
                t = "Playing now"
                if n + 12 + p.width(SMALL, t) <= tw:
                    p.text(tx + tw - p.width(SMALL, t), y + 50, SMALL, GREEN, t)
            self.spot(SIDE, y, w, GAME_H + GAP, "game", e["id"])
        if len(gs) > fit:                      # where this part of the list is
            h = max(20, self.body_h * fit / len(gs))
            p.round(SIDE + w + 7, BODY + (self.body_h - h) * self.top / (len(gs) - fit), 5, h, 2, EDGE)

    def header(self, p: Pen, g, x, y, w, ic) -> float:
        self.picture(p, x, y, ic, g["icon"])
        p.fit(x + ic + 14, y + ic / 2 - 25, w - ic - 14, TITLE, HEADING, g["title"])
        t = f"{g['got']} of {g['n']} achievements"
        if g["state"] == 1:
            t += f", {sum(a['pts'] for a in g['ach'] if a['got'])} of {sum(a['pts'] for a in g['ach'])} points"
        p.fit(x + ic + 14, y + ic / 2 + 3, w - ic - 14, NORMAL, TEXT, t)
        return y + ic

    def overview(self, p: Pen, g, x, y, w) -> None:
        y = self.header(p, g, x, y, w, 64) + 12
        p.meter(x, y, w, 12, g["got"], g["n"])
        y += 24
        if g["state"] != 1:
            p.text(x, y, NORMAL, DIM, "Couldn't load this game's achievements." if g["state"] else "Loading achievements…")
            return
        p.text(x, y, BOLD, "#D2D2D2", "Achievements")
        y += 30
        cols = int((w + 8) // 52)
        gap = (w - cols * 44) / (cols - 1) if cols > 1 else 0
        rows = int((BODY + self.body_h - 8 - y) // 52)
        for i, a in enumerate(self.order(g)[:cols * max(0, rows)]):
            bx, by = x + i % cols * (44 + gap), y + i // cols * 52
            self.badge(p, bx, by, 44, a)
            self.spot(bx, by, 44, 44, "badge", a["id"])

    def ach_h(self, p: Pen, a, w, sel) -> float:
        return 58 + 19 * min(3, len(p.wrap(SMALL, w, a["desc"]))) if sel else 60

    def achievements(self, p: Pen, g, x, y, w) -> None:
        y = self.header(p, g, x, y, w, 56) + 12
        self.shown = 0
        if g["state"] != 1:
            p.text(x, y, NORMAL, DIM, "Couldn't load them. Esc goes back." if g["state"] else "Loading achievements…")
            return
        o = self.order(g)
        end, tw, n = BODY + self.body_h - 30, w - 120, len(o)
        self.ai = max(0, min(self.ai, n - 1))
        self.atop = min(self.atop, self.ai)
        while self.atop < self.ai:                  # the picked one, which is taller, has to fit
            used = sum(self.ach_h(p, o[i], tw, i == self.ai) + 8 for i in range(self.atop, self.ai + 1))
            if y + used - 8 <= end:
                break
            self.atop += 1
        if not n:
            p.text(x, y + 6, NORMAL, TEXT, ("", "Nothing unlocked yet.", "You've unlocked them all!")[self.filter])
        i = self.atop
        while i < n:
            a, sel = o[i], i == self.ai
            h, tx = self.ach_h(p, a, tw, sel), x + 66
            if y + h > end:                         # room for the top of one more: a hint there's more below
                if end - y < 28:
                    break
                p.floor = end
            if sel:
                p.framed(x, y, w, h, 5, PICKED, LINK, 3)
            else:
                p.round(x, y, w, h, 5, ROW)
            self.badge(p, x + 10, y + 8, 44, a)
            p.fit(tx, y + 8, tw, BOLD, LINK if a["got"] else TEXT, a["title"])
            if sel:
                yy = p.para(tx, y + 30, tw, SMALL, TEXT, a["desc"], 3)
                kind = {"missable": ", missable", "progression": ", progression", "win_condition": ", win condition"}.get(a["type"], "")
                p.fit(tx, yy + 2, tw + 34, SMALL, "#A3A3A3", f"Unlocked by {a['rarity']}% of players{kind}")
            else:
                p.fit(tx, y + 30, tw, SMALL, DIM, a["desc"])
            t = str(a["pts"])
            p.text(x + w - 12 - p.width(BOLD, t), y + 8, BOLD, GOLD if a["got"] else "#A3A3A3", t)
            self.spot(x, y, w, min(h + 8, end - y), "ach", i)
            if p.floor is not None:
                p.floor = None
                break
            y += h + 8
            i += 1
        self.shown = i - self.atop
        if n:
            t = (f"{self.ai + 1} of {n}{('', ' unlocked', ' locked')[self.filter]}, "
                 + ("in the set's order" if self.filter and not self.sort else ("unlocked first", "most points first", "easiest first")[self.sort]))
            p.text(x + w - p.width(SMALL, t), BODY + self.body_h - 25, SMALL, DIM, t)

    def games_tab(self, p: Pen) -> None:
        g, st, f = self.picked(), self.lib.state, SIDE
        if g:
            self.lib.select(g["id"])
            self.game_list(p, g)
            x = SIDE + self.list_w + 18
            w = self.w - SIDE - x
            p.round(x, BODY, w, self.body_h, 6, BOX)
            if self.open:
                self.achievements(p, g, x + 14, BODY + 14, w - 28)
                f = self.hint(p, f, "Esc", "Back to games", "back")
                f = self.hint(p, f, "1", ("Unlocked only", "Locked only", "Show all")[self.filter], "filter")
                f = self.hint(p, f, "2", "Sort", "sort")
            else:
                self.spot(x, BODY, w, self.body_h, "panel")
                self.overview(p, g, x + 14, BODY + 14, w - 28)
                f = self.hint(p, f, "Enter", "See achievements", "enter")
        else:
            x, w = SIDE + 24, self.w - 2 * SIDE - 48
            p.round(SIDE, BODY, self.w - 2 * SIDE, self.body_h, 6, BOX)
            console = TABS[self.tab][0]
            title, text = {
                library.SIGNED_OUT: ("See your achievements here", "Sign in to RetroAchievements to track achievements on your "
                                     f"Wii. This then shows the {console} games you've played and what you've unlocked in them."),
                library.ERROR: ("Couldn't load your games", self.lib.why),
                library.LOADING: ("Loading your games…", f"Asking RetroAchievements which {console} games you've played."),
                library.OK: ("No achievements yet", START[self.system]),
            }[st]
            p.fit(x, BODY + 24, w, TITLE, HEADING, title)
            p.para(x, BODY + 58, w, NORMAL, TEXT, text, 9)
            if st == library.SIGNED_OUT:
                f = self.hint(p, f, "Enter", "Sign in", "signin")
        if not self.open:
            f = self.hint(p, f, "Tab", "Switch tab", "tab")
            if st != library.SIGNED_OUT:
                f = self.hint(p, f, "F5", "Try again" if st == library.ERROR else "Refresh", "refresh")
        self.foot_status(p, f)

    # ---- Tools
    def tools_tab(self, p: Pen) -> None:
        f, w = SIDE, self.list_w
        for i, (name, _) in enumerate(TOOLS):
            y = BODY + i * (TOOL_H + TOOL_GAP)
            if i == self.tool:
                p.framed(SIDE, y, w, TOOL_H, 6, PICKED, EDGE if self.form else LINK, 2 if self.form else 3)
            else:
                p.round(SIDE, y, w, TOOL_H, 6, BOX)
            p.fit(SIDE + 16, y + 14, w - 32, BOLD, HEADING if i == self.tool else TEXT, name)
            self.spot(SIDE, y, w, TOOL_H + TOOL_GAP, "tool", i)
        x = SIDE + w + 18
        w = self.w - SIDE - x
        p.round(x, BODY, w, self.body_h, 6, BOX)
        x, w = x + 14, w - 28
        name, what = TOOLS[self.tool]
        p.fit(x, BODY + 14, w, TITLE, HEADING, name)
        y = p.para(x, BODY + 48, w, NORMAL, TEXT, what, 8) + 18
        if self.form:
            y = self.draw_form(p, x, y, w)
        elif self.tool == T_WII:
            y = self.wii_status(p, x, y, w)
        elif self.tool == T_SIGN and self.lib.user:
            y = p.para(x, y, w, SMALL, DIM, f"Signed in as {self.lib.user}.") + 8
        elif self.tool == T_LOGS:
            y = p.para(x, y, w, SMALL, DIM, str(wiira.APPDIR / "logs")) + 8
        if self.busy or self.result:
            p.para(x, y, w, SMALL, TEXT, self.busy or self.result, int((BODY + self.body_h - 10 - y) // 19))
        if self.form:
            f = self.hint(p, f, "Enter", self.form["go"], "submit")
            f = self.hint(p, f, "Tab", "Next box", "next")
            f = self.hint(p, f, "Esc", "Cancel", "back")
        elif not self.busy:
            if self.tool != T_WII:
                f = self.hint(p, f, "Enter", "Start", "start")
            f = self.hint(p, f, "Tab", "Switch tab", "tab")
        self.foot_status(p, f)

    def wii_status(self, p: Pen, x, y, w) -> float:
        p.round(x, y + 5, 10, 10, 5, GREEN if self.live else EDGE)
        y = p.para(x + 18, y, w - 18, BOLD, HEADING, self.status, 2) + 12
        ls = [l for t in self.lines[-60:] for l in p.wrap(SMALL, w, t)]
        for l in ls[-max(1, int((BODY + self.body_h - 10 - y) // 19)):]:
            p.text(x, y, SMALL, DIM, l)
            y += 19
        return y

    def draw_form(self, p: Pen, x, y, w) -> float:
        fm = self.form
        w = min(w, 460)
        for i, fd in enumerate(fm["fields"]):
            p.text(x, y, SMALL, DIM, fd["name"])
            y += 24
            on = i == fm["at"]
            p.framed(x + 2, y, w - 4, 38, 6, BAR, LINK if on else EDGE, 2)
            t = "•" * len(fd["value"]) if fd.get("hide") else fd["value"]
            while p.width(NORMAL, t) > w - 36:
                t = t[1:]
            n = p.text(x + 14, y + 9, NORMAL, HEADING, t)
            if on:
                p.rect(x + 15 + n, y + 9, 2, 20, LINK)
            self.spot(x, y - 4, w, 46, "field", i)
            y += 52
        return y + 4

    def toast(self, p: Pen) -> None:
        now = time.monotonic()
        self.toasts = [t for t in self.toasts if t["until"] > now]
        for i, t in enumerate(self.toasts[-3:]):
            w = min(360, max(p.width(BOLD, t["title"]), p.width(SMALL, t["text"])) + 88)
            x, y = self.w - SIDE - w, TOP + 12 + i * 78
            p.framed(x, y, w, 64, 6, PICKED, GOLD, 2)
            self.picture(p, x + 10, y + 10, 44, f"/Badge/{t['badge']}.png" if t["badge"] else "")
            p.fit(x + 66, y + 11, w - 78, BOLD, HEADING, t["title"])
            p.fit(x + 66, y + 34, w - 78, SMALL, GOLD, t["text"])

    def render(self) -> Image.Image:
        p = Pen(self.w, self.h, self.scale)
        with self.lib.lock:
            self.page(p)
            (self.tools_tab if self.tab == TOOLS_TAB else self.games_tab)(p)
            self.toast(p)
        return p.im

    # ---- the mouse and keyboard
    def pick(self, gid) -> None:
        if gid != self.game:
            self.game, self.ai, self.atop = gid, 0, 0

    def move(self, by) -> None:
        if self.form:
            self.form["at"] = (self.form["at"] + by) % len(self.form["fields"])
        elif self.tab == TOOLS_TAB:
            self.tool, self.result = (self.tool + by) % len(TOOLS), ""
        elif self.open:
            self.ai = max(0, self.ai + by)            # (the drawing keeps it in range)
        else:
            gs = self.lib.of(self.system)
            i = next((k for k, g in enumerate(gs) if g["id"] == self.game), 0)
            if gs:
                i = max(0, min(len(gs) - 1, i + by))
                self.pick(gs[i]["id"])
                self.top = max(min(self.top, i), i - self.fits() + 1)

    def do(self, what) -> None:
        if what == "tab":
            self.switch((self.tab + 1) % len(TABS))
        elif what == "wii":
            self.switch(TOOLS_TAB)
            self.tool = T_WII
        elif what == "enter":
            if self.picked():
                self.open, self.ai, self.atop = True, 0, 0
        elif what == "back":
            self.open, self.form, self.result = False, None, ""
        elif what == "filter":
            self.filter, self.ai, self.atop = (self.filter + 1) % 3, 0, 0
        elif what == "sort":
            self.sort, self.ai, self.atop = (self.sort + 1) % 3, 0, 0
        elif what == "refresh":
            self.lib.refresh()
        elif what == "signin":
            self.switch(TOOLS_TAB)
            self.tool = T_SIGN
            self.start()
        elif what == "start":
            self.start()
        elif what == "submit":
            self.submit()
        elif what == "next":
            self.move(1)

    def switch(self, tab) -> None:
        self.tab, self.open, self.form, self.result = tab, False, None, ""

    def click(self, x, y) -> None:
        for hx, hy, hw, hh, kind, i in reversed(self.hits):
            if not (hx <= x < hx + hw and hy <= y < hy + hh):
                continue
            if kind == "tab":
                self.switch(i)
            elif kind == "do":
                self.do(i)
            elif kind == "game":
                if self.open or i != self.game:
                    self.pick(i)
                    self.open = False
                else:
                    self.do("enter")
            elif kind == "panel":
                self.do("enter")
            elif kind == "badge":                    # open the list at this one
                self.do("enter")
                self.filter = 0
                self.ai = next((k for k, a in enumerate(self.order(self.picked())) if a["id"] == i), 0)
                self.atop = self.ai
            elif kind == "ach":
                self.ai = i
            elif kind == "tool" and not self.busy:
                again = i == self.tool and not self.form
                self.tool, self.form, self.result = i, None, ""
                if again and i != T_WII:
                    self.start()
            elif kind == "field":
                self.form["at"] = i
            return

    def wheel(self, x, by) -> None:
        if self.tab == TOOLS_TAB or self.form:
            return
        if self.open and x > SIDE + self.list_w:
            self.ai = max(0, self.ai + by)
        else:
            self.top += by

    def key(self, name, char, ctrl=False) -> None:
        if self.form:
            fd = self.form["fields"][self.form["at"]]
            if name == "BackSpace":
                fd["value"] = "" if ctrl else fd["value"][:-1]
            elif name in ("Return", "KP_Enter"):
                if self.form["at"] + 1 < len(self.form["fields"]) and not self.form["fields"][-1]["value"]:
                    self.move(1)
                else:
                    self.submit()
            elif name in ("Tab", "Down"):
                self.move(1)
            elif name in ("ISO_Left_Tab", "Up"):
                self.move(-1)
            elif name == "Escape":
                self.do("back")
            elif char and char.isprintable() and not ctrl:
                self.type(char)
            return
        page = max(1, self.shown)
        if name in ("Up", "Down"):
            self.move(-1 if name == "Up" else 1)
        elif name in ("Prior", "Next") or (self.open and name in ("Left", "Right")):
            self.move(page if name in ("Next", "Right") else -page)
        elif name in ("Return", "KP_Enter", "Right"):
            if self.tab == TOOLS_TAB:
                if name != "Right" and self.tool != T_WII and not self.busy:
                    self.start()
            elif self.lib.state == library.SIGNED_OUT:
                self.do("signin")
            elif not self.open:
                self.do("enter")
        elif name in ("Escape", "BackSpace"):
            self.do("back")
        elif name == "Tab":
            self.do("tab")
        elif name == "F5":
            self.do("refresh")
        elif char in ("1", "2") and self.open:
            self.do("filter" if char == "1" else "sort")

    def type(self, text) -> None:
        fd = self.form["fields"][self.form["at"]]
        fd["value"] = (fd["value"] + "".join(c for c in text if c.isprintable()))[:fd.get("max", 128)]

    # ---- what the tools do
    def start(self) -> None:
        self.result = ""
        if self.tool == T_SIGN:
            self.form = dict(go="Sign in", at=0, fields=[dict(name="User name", value=""), dict(name="Password", value="", hide=True)])
        elif self.tool == T_ENTER:
            self.form = dict(go="Save", at=0, fields=[
                dict(name="Game ID (for example RMCE01)", value=self.playing.get("game", ""), max=6),
                dict(name="Hash (32 characters)", value="", max=32)])
            self.form["at"] = int(bool(self.form["fields"][0]["value"]))
        elif self.tool == T_TEST:
            if self.live:
                self.settings["_test"] = True
                self.result = "Sending..."
            else:
                self.result = "The Wii isn't connected. Start a game first and wait until it shows up here."
        elif self.tool == T_LOGS:
            d = wiira.APPDIR / "logs"
            d.mkdir(parents=True, exist_ok=True)
            os.startfile(d)
        elif self.tool == T_HASH and self.root:
            path = filedialog.askopenfilename(parent=self.root, title="Choose a Wii game",
                                              filetypes=[("Wii games", "*.iso *.wbfs"), ("All files", "*.*")])
            if path:
                self.hash_file(path)

    def submit(self) -> None:
        a, b = (f["value"].strip() if not f.get("hide") else f["value"] for f in self.form["fields"])
        if self.tool == T_ENTER:
            gid, md5 = a.upper(), b.lower()
            if len(gid) != 6 or not gid.isalnum():
                self.result = "A game ID has 6 letters and digits, like RMCE01."
            elif len(md5) != 32 or any(c not in "0123456789abcdef" for c in md5):
                self.result = "A hash has 32 characters: 0 to 9 and a to f."
            else:
                self.form = None
                self.save_hash(gid, md5)
        elif not a or not b:
            self.result = "Fill in both boxes."
        else:
            self.form = None
            self.busy = "Signing in…"
            threading.Thread(target=self.sign_in, args=(a, b), daemon=True).start()

    def save_hash(self, gid, md5) -> None:
        self.settings.setdefault("games", {})[gid] = md5
        self.settings["_retry"] = True
        wiira.save_settings(self.settings)
        self.result = f"Saved for {gid}:\n{md5}"

    def hash_file(self, path) -> None:
        self.switch(TOOLS_TAB)
        self.tool, self.busy = T_HASH, f"Hashing {os.path.basename(path)}…"

        def work():
            try:
                self.events.put(("hashed", dict(zip(("gid", "md5"), wiira.hash_game(path)))))
            except Exception as e:   # noqa: BLE001  (any damaged file: say so)
                self.events.put(("failed", {"text": f"Couldn't hash that file: {e}"}))
        threading.Thread(target=work, daemon=True).start()

    def sign_in(self, user, password) -> None:
        import json
        import urllib.parse
        status, body = self.http(library.SITE, urllib.parse.urlencode({"r": "login2", "u": user, "p": password}).encode(), None)
        try:
            d = json.loads(body)
        except ValueError:
            d = {}
        if d.get("Success") and d.get("Token"):
            self.events.put(("signed_in", {"user": d.get("User") or user, "token": d["Token"]}))
        else:
            self.events.put(("failed", {"text": "Couldn't reach RetroAchievements. Check the internet connection." if status < 0
                                        else d.get("Error") or f"Couldn't sign in (HTTP {status})."}))

    # ---- from the other threads
    def take(self, what, e) -> None:
        if what == "log":
            if " Wii: VBI" not in e["text"]:           # (the module's own notes: only in the log file)
                self.lines = (self.lines + [e["text"]])[-200:]
        elif what == "looking":
            self.status, self.live = "Looking for the Wii", False
        elif what == "connected":
            self.status = "Wii found: loading the game"
        elif what == "playing":
            self.playing, self.live = e, True
            self.status = e["title"] or e["game"]
            system = library.GAMECUBE if e.get("gamecube") and library.GAMECUBE in library.CONSOLES else library.WII
            self.lib.playing(e["id"], e["title"], e["total"], e["got"], system)
            if self.tab != TOOLS_TAB and not self.open:       # show it, unless something else is being read
                self.tab = next(i for i, t in enumerate(TABS) if t[1] == system)
            if not (self.open and self.system == system):
                self.games_at[system][0] = e["id"]
                if self.system == system:
                    self.ai = self.atop = 0
        elif what == "nothing":
            self.playing, self.live = {"game": e["game"]}, False
            self.status = f"No achievements for {e['game']}" if e["md5"] else f"No hash for {e['game']}"
        elif what == "unlock":
            badge = self.lib.unlocked(e["id"], e["ach"])
            self.toasts.append(dict(title=e["title"], text=f"Achievement unlocked, {e['points']} points", badge=badge,
                                    until=time.monotonic() + 7))
        elif what == "tested":
            if self.tool == T_TEST:
                self.result = "Sent. Look at the bottom right corner of the TV."
        elif what == "hashed":
            self.busy = ""
            self.save_hash(e["gid"], e["md5"])
        elif what == "failed":
            self.busy, self.result = "", e["text"]
        elif what == "signed_in":
            self.busy, self.result = "", f"Signed in as {e['user']}. Your games are under Wii."
            self.settings.update(username=e["user"], token=e["token"])
            wiira.save_settings(self.settings)
            self.lib.sign_in(e["user"], e["token"])
            self.track()
        self.dirty = True

    def track(self) -> None:
        """(Re)start the tracker with the account in the settings."""
        old = getattr(self, "tracker", None)
        self.settings["_stop"] = True

        def work():
            if old:
                old.join()
            self.settings.pop("_stop", None)
            while True:
                try:
                    rc = wiira.RC(http=self.http)
                    r, err = rc.login_token(self.settings["username"], self.settings["token"])
                    if r == 0:
                        wiira.log(f"Signed in to RetroAchievements as {rc.user()[0]} (casual mode)")
                        for k in ("_loaded_id", "_loaded_md5", "_stream"):
                            self.settings.pop(k, None)
                        wiira.track(rc, self.settings)
                        return
                    wiira.log(f"RetroAchievements sign-in failed: {err} ({r}). Trying again in 30 seconds")
                except Exception as e:   # noqa: BLE001  (keep the window alive, and say why)
                    wiira.log(f"Error: {type(e).__name__}: {e}")
                for _ in range(300):
                    if self.settings.get("_stop"):
                        return
                    time.sleep(0.1)
        self.tracker = threading.Thread(target=work, daemon=True)
        self.tracker.start()

    # ---- the window
    def run(self, path: str | None = None) -> int:
        r = self.root
        self.dpi = max(1.0, r.winfo_fpixels("1i") / 96)
        r.title("RA-WiiFi")
        r.configure(bg=BG)
        w, h = round(1068 * self.dpi), round(600 * self.dpi)
        r.geometry(f"{w}x{h}+{max(0, (r.winfo_screenwidth() - w) // 2)}+{max(0, (r.winfo_screenheight() - h) // 3)}")
        r.minsize(round(760 * self.dpi), round(440 * self.dpi))
        view = tk.Label(r, bd=0, bg=BG)
        view.pack(fill="both", expand=True)
        self.photos = [ImageTk.PhotoImage(im) for im in icons()]
        r.iconphoto(True, *self.photos)
        try:                                       # a dark title bar, like the rest
            r.update_idletasks()
            on = ctypes.c_int(1)
            ctypes.windll.dwmapi.DwmSetWindowAttribute(ctypes.windll.user32.GetParent(r.winfo_id()), 20, ctypes.byref(on), 4)
        except (AttributeError, OSError):
            pass

        def size(e):
            # letters as big as on the Wii's screen in a small window; a bigger one shows more
            self.scale = min(2.0 * self.dpi, max(0.8, min(e.width / 854, e.height / 480), min(1.25 * self.dpi, e.width / 854)))
            self.scale = min(self.scale, e.width / 760)
            self.w, self.h = e.width / self.scale, e.height / self.scale
            self.dirty = True

        def at(e):
            return e.x / self.scale, e.y / self.scale

        def click(e):
            self.click(*at(e))
            self.dirty = True

        def wheel(e):
            self.wheel(at(e)[0], -1 if e.delta > 0 else 1)
            self.dirty = True

        def hover(e):
            x, y = at(e)
            on = any(hx <= x < hx + hw and hy <= y < hy + hh for hx, hy, hw, hh, *_ in self.hits)
            view.configure(cursor="hand2" if on else "")

        def key(e):
            ctrl = bool(e.state & 4) and not e.state & 0x20000      # (AltGr is Ctrl+Alt)
            if ctrl and e.keysym.lower() == "v":
                if self.form:
                    try:
                        self.type(r.clipboard_get().strip())
                    except tk.TclError:
                        pass
            else:
                self.key("ISO_Left_Tab" if e.keysym == "Tab" and e.state & 1 else e.keysym, e.char, ctrl)
            self.dirty = True
            return "break"

        view.bind("<Configure>", size)
        view.bind("<Button-1>", click)
        view.bind("<Motion>", hover)
        r.bind("<MouseWheel>", wheel)
        r.bind("<Key>", key)

        def tick():
            try:
                while True:
                    self.take(*self.events.get_nowait())
            except queue.Empty:
                pass
            if self.toasts and self.toasts[0]["until"] < time.monotonic():
                self.dirty = True
            if self.dirty and r.state() != "iconic":
                self.dirty = False
                self.shot = ImageTk.PhotoImage(self.render())
                view.configure(image=self.shot)
            r.after(30, tick)

        wiira.notify = lambda what, **e: self.events.put((what, e))
        wiira.open_log()
        if self.settings.get("token"):
            self.lib.sign_in(self.settings.get("username", ""), self.settings["token"])
            self.track()
        if path:
            self.hash_file(path)
        tick()
        r.mainloop()
        return 0


def icons() -> list[Image.Image]:
    """The window's icon: RA-WiiFi's own trophy (wii_popup/icons)."""
    im = Image.open(wiira.RES / "icon.png").convert("RGBA")
    return [im.resize((n, n), Image.LANCZOS if n < im.width else Image.NEAREST) for n in (256, 48, 32, 16)]


def main(path: str | None = None) -> int:
    try:
        ctypes.windll.shcore.SetProcessDpiAwareness(1)
    except (AttributeError, OSError):
        pass
    settings = wiira.load_settings()
    return Gui(tk.Tk(), settings).run(path)


if __name__ == "__main__":
    sys.exit(main())
