"""Build wiira_rc.dll (rcheevos + wiira_shim.c) with Visual Studio's Clang (clang-cl).

usage: python build_dll.py      (finds vcvars64.bat under Program Files\\Microsoft Visual Studio)
Output: ../wiira_rc.dll
"""
import glob
import os
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.path.join(HERE, "..", ".."))
RC = os.path.join(ROOT, "third_party", "rcheevos")


def vcvars() -> str:
    for root in (r"C:\Program Files\Microsoft Visual Studio", r"C:\Program Files (x86)\Microsoft Visual Studio"):
        hits = glob.glob(os.path.join(root, "*", "*", "VC", "Auxiliary", "Build", "vcvars64.bat"))
        if hits:
            return sorted(hits)[-1]
    raise SystemExit("Visual Studio C++ tools not found (vcvars64.bat)")


def clang_cl() -> str:
    for root in (r"C:\Program Files\Microsoft Visual Studio", r"C:\Program Files (x86)\Microsoft Visual Studio"):
        hits = glob.glob(os.path.join(root, "*", "*", "VC", "Tools", "Llvm", "x64", "bin", "clang-cl.exe"))
        if hits:
            return sorted(hits)[-1]
    raise SystemExit("clang-cl not found: install the Visual Studio component 'C++ Clang tools for Windows'")


def main() -> int:
    srcs = [os.path.join(HERE, "wiira_shim.c"), os.path.join(HERE, "wiira_plan.c"), os.path.join(HERE, "rc_game_arena_pc.c")]
    for sub in ("src", os.path.join("src", "rapi"), os.path.join("src", "rcheevos"), os.path.join("src", "rhash")):
        srcs += sorted(glob.glob(os.path.join(RC, sub, "*.c")))
    skip = ("rc_game_arena.c", "rc_libretro.c", "rc_client_raintegration.c", "hash_zip.c", "hash_encrypted.c", "aes.c")
    srcs = [s for s in srcs if os.path.basename(s) not in skip]
    build = os.path.join(HERE, "build")
    os.makedirs(build, exist_ok=True)
    out = os.path.abspath(os.path.join(HERE, "..", "wiira_rc.dll"))
    # clang-cl, not cl: the wii-ra-adapter fork of rcheevos uses GCC atomics (__atomic_*).
    flags = ["/nologo", "/O2", "/MT", "/LD", "/W1", "/utf-8", "-Wno-everything",
             f'"/clang:-fmacro-prefix-map={ROOT}{os.sep}="',   # (assert() keeps file names: without this PC's folders)
             f'/FI"{os.path.join(HERE, "pc_compat", "wiira_pc.h")}"', "/DRC_DISABLE_LUA", "/DRC_SHARED", "/DRC_HASH_NO_ZIP",
             "/DRC_HASH_NO_ENCRYPTED", "/D_CRT_SECURE_NO_WARNINGS",
             f'/I"{os.path.join(HERE, "pc_compat")}"', f'/I"{os.path.join(RC, "include")}"', f'/I"{os.path.join(RC, "src")}"', f'/I"{RC}"',
             f'/Fo"{build}\\\\"', f'/Fe"{out}"']
    cmd = f'"{vcvars()}" >nul && "{clang_cl()}" {" ".join(flags)} ' + " ".join(f'"{s}"' for s in srcs)
    r = subprocess.run(f'cmd /c "{cmd}"', shell=True, capture_output=True, text=True)
    lines = [l for l in (r.stdout + r.stderr).splitlines()
             if l.strip() and not l.endswith(".c") and "Creating library" not in l]
    print("\n".join(lines[-40:]))
    if r.returncode:
        return r.returncode
    print(f"built {out}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
