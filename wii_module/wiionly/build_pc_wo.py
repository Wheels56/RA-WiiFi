"""Build and run the PC test of the Wii-only core (pc_wo_test.c).
usage: python build_pc_wo.py OUTDIR [seconds]
Signs in with the PC app's saved token (read here, passed via the environment, never printed)."""
import glob, json, os, subprocess, sys
HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.path.join(HERE, "..", ".."))
B = os.path.join(ROOT, "third_party", "bearssl")
RC = os.path.join(ROOT, "third_party", "rcheevos")
NATIVE = os.path.join(ROOT, "pc_app", "native")
sys.path.insert(0, NATIVE)
from build_dll import clang_cl, vcvars
M32 = "--32" in sys.argv          # pointer sizes like the Wii's (needs the x86 libraries)
sys.argv = [a for a in sys.argv if a != "--32"]
VC = vcvars().replace("vcvars64.bat", "vcvarsamd64_x86.bat") if M32 else vcvars()
out = sys.argv[1]
os.makedirs(out, exist_ok=True)
rc = []
for sub in ("src", os.path.join("src", "rapi"), os.path.join("src", "rcheevos")):
    rc += sorted(glob.glob(os.path.join(RC, sub, "*.c")))
skip = ("rc_game_arena.c", "rc_libretro.c", "rc_client_raintegration.c", "rc_client_external.c", "rc_api_editor.c")
rc = [s for s in rc if os.path.basename(s) not in skip] + [os.path.join(RC, "src", "rhash", "md5.c"), os.path.join(NATIVE, "rc_game_arena_pc.c")]
bear = glob.glob(os.path.join(B, "src", "**", "*.c"), recursive=True)
mine = [os.path.join(HERE, f) for f in ("wo_core.c", "wo_preparse.c", "wo_heap.c", "ra_https.c", "wo_inflate.c", "pc_wo_test.c")] + [os.path.join(HERE, "..", "feas", "json_slim.c")]
defs = os.environ.get("WO_EXTRA_DEFS", "").split() + ["/DRC_NO_THREADS", "/DRC_COMPACT_OPERAND", "/DRC_JSON_INPLACE", "/DRC_DROP_INDIRECT_CONDITIONS", "/DRC_CLIENT_PREPARSED_TRIGGERS", "/DRC_CLIENT_RICH_PRESENCE_GATE", "/DRC_API_SLIM_FIELDS", "/DRC_INCREMENTAL_UPD", "/DRC_SHORT_CIRCUIT", "/DRC_DIRTY_EVAL", "/DRC_FAST_INDIRECT", "/DRC_COND_SKIP", "/DRC_RESET_SKIP", "/DRC_ALIGN_CONDITIONS", "/DRC_FIXPOINT_SKIP", "/DRC_FAST_FLOAT", "/DRC_NO_RESOLVE_PROFILE", "/DRC_DISABLE_LUA", "/DWO_POISON", "/D_CRT_SECURE_NO_WARNINGS",
        "/DBR_AES_X86NI=0", "/DBR_SSE2=0", "/DBR_RDRAND=0", "/DBR_POWER8=0", "/DBR_amd64=0", "/DBR_i386=0"]
inc = ["/I" + p for p in (HERE, os.path.join(HERE, "..", "feas"), os.path.join(B, "inc"), os.path.join(B, "src"),
                          os.path.join(RC, "include"), os.path.join(RC, "src"), RC, os.path.join(NATIVE, "pc_compat"))]
fo = "/Fo" + out.replace("\\", "/") + "/"
def run(args):
    rsp = os.path.join(out, "args.rsp")
    open(rsp, "w").write("\n".join('"%s"' % a.replace("\\", "/") for a in (["-m32"] if M32 else []) + args))
    r = subprocess.run(f'cmd /c ""{VC}" >nul && "{clang_cl()}" @"{rsp}""', shell=True, capture_output=True, text=True)
    msg = [l for l in (r.stdout + r.stderr).splitlines() if l.strip() and not l.strip().endswith(".c")]
    if msg: print("\n".join(msg[-30:]))
    return r.returncode
base = ["/nologo", "/O1", "/Gy", "/w", "/c", fo] + defs + inc
if run(base + ["/FI" + os.path.join(HERE, "wo_pc_alloc.h")] + rc + mine[:2]): sys.exit(1)       # rcheevos + core: Wii heap
bout = os.path.join(out, "bear")                  # BearSSL has an md5.c of its own
os.makedirs(bout, exist_ok=True)
if run([a if a != fo else "/Fo" + bout.replace("\\", "/") + "/" for a in base] + bear): sys.exit(1)
if run(base + mine[2:]): sys.exit(1)
objs = [os.path.join(out, os.path.splitext(os.path.basename(s))[0] + ".obj") for s in rc + mine] + \
       [os.path.join(bout, os.path.splitext(os.path.basename(s))[0] + ".obj") for s in bear]
if run(["/nologo", "/Fe" + os.path.join(out, "pc_wo_test.exe")] + objs + ["/link", "/OPT:REF", "ws2_32.lib", "bcrypt.lib", "winmm.lib"]): sys.exit(1)
s = json.load(open(os.path.join(os.environ["APPDATA"], "RA-WiiFi", "settings.json")))
env = dict(os.environ, WO_USER=s["username"], WO_TOKEN=s["token"], WO_HASH=s["games"]["RLGE64"])
sys.exit(subprocess.run([os.path.join(out, "pc_wo_test.exe")] + sys.argv[2:], env=env).returncode)
