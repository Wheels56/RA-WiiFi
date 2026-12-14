"""Build and run test_helpers.c (needs SoftFloat for wo_float.c's printf helper)."""
import glob, os, re, subprocess, sys
HERE = os.path.dirname(os.path.abspath(__file__))
WO = os.path.dirname(HERE)
ROOT = os.path.abspath(os.path.join(WO, "..", ".."))
SF = os.path.join(ROOT, "third_party", "softfloat", "source")
sys.path.insert(0, os.path.join(ROOT, "pc_app", "native"))
from build_dll import clang_cl
out = sys.argv[1]
os.makedirs(out, exist_ok=True)
def wanted(b):
    if any(k in b for k in ("F128", "f128", "extF80", "F80", "F16", "f16")): return False
    return not re.fullmatch(r"s_\w*M\.c", b)
sf = [f for f in glob.glob(os.path.join(SF, "*.c")) + glob.glob(os.path.join(SF, "8086", "*.c")) if wanted(os.path.basename(f))]
srcs = sf + [os.path.join(HERE, "test_helpers.c"), os.path.join(WO, "wo_libgcc.c"), os.path.join(WO, "wo_float.c"), os.path.join(WO, "wo_heap.c")]
args = ["/nologo", "/O1", "/w", "/DSOFTFLOAT_FAST_INT64", "/D_CRT_SECURE_NO_WARNINGS", "/I" + os.path.join(WO, "sf_platform"),
        "/I" + os.path.join(SF, "include"), "/I" + os.path.join(SF, "8086"), "/I" + WO,
        "/Fo" + out.replace("\\", "/") + "/", "/Fe" + os.path.join(out, "test_helpers.exe")] + srcs
rsp = os.path.join(out, "args.rsp")
open(rsp, "w").write("\n".join('"%s"' % a.replace("\\", "/") for a in args))
r = subprocess.run([clang_cl(), "@" + rsp], capture_output=True, text=True)
msg = [l for l in (r.stdout + r.stderr).splitlines() if l.strip() and not l.strip().endswith(".c")]
if r.returncode: print("\n".join(msg[-30:])); sys.exit(1)
sys.exit(subprocess.run([os.path.join(out, "test_helpers.exe")]).returncode)
