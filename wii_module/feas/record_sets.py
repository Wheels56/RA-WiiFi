"""Save the achievement data rcheevos downloads for some Wii games (for measure_rc.c).

usage: python record_sets.py [game_id ...]
Signs in with RA-WiiFi's saved token (the same way the app does) and loads each game through the
real rc_client in wiira_rc.dll. The game-ID lookup and "start session" are answered here, so any game
can be loaded by its RA game ID and the site never marks you as playing it. Each game's server
answer is saved to sets/<game id>.json next to this script (not committed: it's RA's data).
"""
import json
import sys
import time
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent.parent / "pc_app"))
import wiira  # noqa: E402

GAMES = [11088, 34581, 189, 11071, 195, 100, 204, 202]
OUT = HERE / "sets"


def main() -> int:
    games = [int(a) for a in sys.argv[1:]] or GAMES
    OUT.mkdir(exist_ok=True)
    want = {}

    def http(url, post, ctype):
        form = dict(p.split("=", 1) for p in (post or b"").decode().split("&") if "=" in p)
        r = form.get("r", "")
        if r == "gameid":
            return 200, json.dumps({"Success": True, "GameID": want["gid"]}).encode()
        if r == "startsession":
            return 200, json.dumps({"Success": True, "Unlocks": [], "HardcoreUnlocks": [],
                                    "ServerNow": int(time.time())}).encode()
        if r == "achievementsets":   # by game ID: the hash given to rc_client is made up
            post = b"&".join(p for p in post.split(b"&") if not p.startswith(b"m=")) + b"&g=%d" % want["gid"]
        status, body = wiira.http_call(url, post, ctype)
        if r == "achievementsets":
            (OUT / f"{want['gid']}.json").write_bytes(body)
        return status, body

    s = wiira.load_settings()
    rc = wiira.RC(http=http, dll_path=HERE.parent.parent / "pc_app" / "wiira_rc.dll")
    r, err = rc.login_token(s.get("username", ""), s.get("token", ""))
    if r != 0:
        print("sign-in failed:", err)
        return 1
    for gid in games:
        want["gid"] = gid
        r, err = rc.load_game(f"{gid:032x}")
        g = rc.game()
        sm = rc.summary()
        print(f"{gid}: {g[1]!r} load={r} {err} achievements={sm.num_core}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
