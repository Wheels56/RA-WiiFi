"""Build pc_test.exe (ra_tls.c + BearSSL) with Visual Studio's clang-cl, the compiler pc_app uses."""
import glob, os, subprocess, sys
HERE = os.path.dirname(os.path.abspath(__file__))
B = os.path.join(HERE, "..", "..", "third_party", "bearssl")
sys.path.insert(0, os.path.join(HERE, "..", "..", "pc_app", "native"))
from build_dll import clang_cl
out = os.path.join(os.environ.get("FEAS_OUT", HERE), "pc_build")
os.makedirs(out, exist_ok=True)
srcs = glob.glob(os.path.join(B, "src", "**", "*.c"), recursive=True) + [os.path.join(HERE, f) for f in ("ra_tls.c", "pc_test.c")]
cmd = [clang_cl(), "/nologo", "/O1", "/Gy", "/w", "/DBR_AES_X86NI=0", "/DBR_SSE2=0", "/DBR_RDRAND=0", "/DBR_POWER8=0", "/DBR_amd64=0", "/DBR_i386=0", "/I" + os.path.join(B, "inc"), "/I" + os.path.join(B, "src"),
       "/Fo" + out.replace("\\", "/") + "/","/Fe" + os.path.join(out, "pc_test.exe")] + srcs + ["/link", "/OPT:REF", "ws2_32.lib", "bcrypt.lib"]
rsp = os.path.join(out, "args.rsp")
open(rsp, "w").write("\n".join('"%s"' % a for a in cmd[1:]))
r = subprocess.run([cmd[0], "@" + rsp], capture_output=True, text=True)
print((r.stdout + r.stderr)[-3000:]); sys.exit(r.returncode)
