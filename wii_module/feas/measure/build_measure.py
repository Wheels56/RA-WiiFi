"""Build measure_rc.exe: rcheevos (third_party, the wii-ra-adapter fork) with counted heap calls.
usage: python build_measure.py [outdir]   then: outdir/measure_rc.exe <sets folder>"""
import glob, os, subprocess, sys
HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.path.join(HERE, "..", "..", ".."))
RC = os.path.join(ROOT, "third_party", "rcheevos")
NATIVE = os.path.join(ROOT, "pc_app", "native")
sys.path.insert(0, NATIVE)
from build_dll import clang_cl, vcvars
M32 = "--32" in sys.argv   # 32-bit build: pointer sizes like the Wii's Starlet
DEFS = ["/D" + a[2:] for a in sys.argv[1:] if a.startswith("-D")]   # extra rcheevos options, e.g. -DRC_COMPACT_OPERAND
args = [a for a in sys.argv[1:] if a != "--32" and not a.startswith("-D")]
out = os.path.abspath(args[0] if args else os.path.join(HERE, "build"))
VC = vcvars().replace("vcvars64.bat", "vcvarsamd64_x86.bat") if M32 else vcvars()
os.makedirs(out, exist_ok=True)
srcs = [os.path.join(NATIVE, "rc_game_arena_pc.c")]
for sub in ("src", os.path.join("src", "rapi"), os.path.join("src", "rcheevos"), os.path.join("src", "rhash")):
    srcs += sorted(glob.glob(os.path.join(RC, sub, "*.c")))
skip = ("rc_game_arena.c", "rc_libretro.c", "rc_client_raintegration.c", "hash_zip.c", "hash_encrypted.c", "aes.c")
srcs = [s for s in srcs if os.path.basename(s) not in skip]
if "/DRC_CLIENT_PREPARSED_TRIGGERS" in DEFS:   # streamed parsing, as the Wii-only module does
    srcs.append(os.path.join(ROOT, "wii_module", "wiionly", "wo_preparse.c"))
common = (["-m32"] if M32 else []) + ["/nologo", "/O2", "/MT", "/utf-8", "-Wno-everything", "/DRC_DISABLE_LUA", "/D_CRT_SECURE_NO_WARNINGS",
          "/DRC_HASH_NO_ZIP", "/DRC_HASH_NO_ENCRYPTED", *DEFS, f'/I{HERE}', f'/I{os.path.join(NATIVE, "pc_compat")}', f'/I{os.path.join(RC, "include")}', f'/I{os.path.join(RC, "src")}', f'/I{RC}', f'/I{os.path.join(ROOT, "wii_module", "wiionly")}']
def run(args):
    rsp = os.path.join(out, "args.rsp")
    open(rsp, "w").write("\n".join('"%s"' % a.replace("\\", "/") for a in args))
    r = subprocess.run(f'cmd /c ""{VC}" >nul && "{clang_cl()}" @"{rsp}""', shell=True, capture_output=True, text=True)
    lines = [l for l in (r.stdout + r.stderr).splitlines() if l.strip() and not l.endswith(".c")]
    if r.returncode: print("\n".join(lines[-30:]))
    return r.returncode
o = out.replace("\\", "/") + "/"
if run(common + ["/DCA_IMPL", "/c", "/Fo" + o, os.path.join(HERE, "count_alloc.c"), os.path.join(HERE, "measure_rc.c"), os.path.join(HERE, "..", "json_slim.c"), os.path.join(HERE, "census.c"), os.path.join(ROOT, "wii_module", "wiionly", "wo_heap.c")]): sys.exit(1)
if run(common + ["/FI" + os.path.join(HERE, "count_alloc.h"), "/c", "/Fo" + o] + srcs): sys.exit(1)
objs = [os.path.join(out, os.path.splitext(os.path.basename(s))[0] + ".obj") for s in srcs + ["count_alloc.c", "measure_rc.c", "json_slim.c", "census.c", "wo_heap.c"]]
if run((["-m32"] if M32 else []) + ["/nologo", "/MT", "/Fe" + os.path.join(out, "measure_rc.exe")] + objs): sys.exit(1)
print("built", os.path.join(out, "measure_rc.exe"))
