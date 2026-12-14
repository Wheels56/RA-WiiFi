"""Check json_slim with options: python slim_check.py OUTDIR (needs slim_test.exe built in OUTDIR)."""
import glob, json, os, subprocess, sys
out = sys.argv[1]
HERE = os.path.dirname(os.path.abspath(__file__))
sets = sorted(glob.glob(os.path.join(HERE, "..", "sets", "*.json")))
RP = "Display:\\nOn Real Hardware!"
bad = 0
for f in sets:
    src = json.load(open(f, encoding="utf-8"))
    achs = [a for s in src["Sets"] for a in s["Achievements"]]
    unl = [a["ID"] for a in achs[::3]]
    env = dict(os.environ, SLIM_UNLOCKED=",".join(map(str, unl)), SLIM_RP=RP)
    r = subprocess.run([os.path.join(out, "slim_test.exe"), out, f.replace("\\", "/")], env=env, capture_output=True, text=True)
    res = json.load(open(os.path.join(out, os.path.basename(f)), encoding="utf-8"))
    rachs = [a for s in res["Sets"] for a in s["Achievements"]]
    msgs = []
    if len(rachs) != len(achs): msgs.append("achievement count changed")
    for a, b in zip(achs, rachs):
        want = "0=1" if a["ID"] in unl else a["MemAddr"]
        if b["ID"] != a["ID"] or b["MemAddr"] != want: msgs.append(f"ach {a['ID']} logic wrong"); break
        if any(b[k] != "" for k in ("Title", "Description", "Author", "BadgeName", "BadgeURL", "BadgeLockedURL") if k in b):
            msgs.append(f"ach {a['ID']} text kept"); break
        if b["Points"] != a["Points"] or b["Flags"] != a["Flags"]: msgs.append(f"ach {a['ID']} points/flags changed"); break
    rp_want = "Display:\nOn Real Hardware!" if len(json.dumps(src.get("RichPresencePatch") or "")) - 2 >= len(RP) else ""
    if src.get("RichPresencePatch") and res.get("RichPresencePatch") != rp_want: msgs.append("rich presence wrong")
    if any(s.get("Leaderboards") for s in res["Sets"]): msgs.append("leaderboards kept")
    if res["Title"] != src["Title"] or res.get("GameId") != src.get("GameId"): msgs.append("game fields changed")
    print(f"{os.path.basename(f):12} {r.stdout.strip().split(': ',1)[-1]}  {'OK' if not msgs else 'FAIL: ' + '; '.join(msgs)}")
    bad += bool(msgs)
print("all OK" if not bad else f"{bad} FAILED")
sys.exit(bad)
