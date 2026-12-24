"""Build RAWIFI.app: the wii-ra-adapter ra-module with the Wi-Fi link (net_link.c).

usage: python build.py
Needs an arm-none-eabi GCC (Arm GNU Toolchain 13.x tested): set ARM_GCC to its full path, unpack
it into tools\\arm-gnu-toolchain-*\\ at the top of this repo, or have it on PATH.
Output: build/rawifi.elf, ../release/RAWIFI.app
"""
import glob
import os
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.path.join(HERE, ".."))
SRC = os.path.join(HERE, "source")
LIB = os.path.join(HERE, "cios-lib")


def find_gcc() -> str:
    if os.environ.get("ARM_GCC"):
        return os.environ["ARM_GCC"]
    pats = [os.path.join(ROOT, "tools", "arm-gnu-toolchain-*", "bin", "arm-none-eabi-gcc*")]
    for p in pats:
        hits = glob.glob(p)
        if hits:
            return hits[0]
    return "arm-none-eabi-gcc"


NO_WIFI = "--no-wifi" in sys.argv   # test build: never starts Wi-Fi


def main() -> int:
    gcc = find_gcc()
    build = os.path.join(HERE, "build")
    os.makedirs(build, exist_ok=True)
    arch = ["-mcpu=arm926ej-s", "-mthumb", "-mthumb-interwork", "-mbig-endian", "-mfloat-abi=soft"]
    cflags = arch + ["-Os", "-std=gnu89", "-ffreestanding", "-fno-builtin", "-fomit-frame-pointer",
                     "-ffunction-sections", "-fdata-sections", "-fno-common", "-fno-strict-aliasing", "-fno-jump-tables",
                     "-Wall", "-Wno-builtin-macro-redefined", "-Wno-unused-but-set-variable",
                     "-Wno-unused-function", "-Wno-unused-variable", "-Wno-pointer-sign",
                     "-Wno-address-of-packed-member", "-Wno-int-to-pointer-cast", "-Wno-pointer-to-int-cast",
                     "-DRA_LINK_NET=1", "-DRA_MAX_CHAIN_NODES=64", "-I", SRC, "-I", LIB] + (["-DRA_NET_DISABLED=1"] if NO_WIFI else [])
    sources = [os.path.join(SRC, f) for f in ("main.c", "exi.c", "vi.c", "led.c", "net_link.c", "extras.c", "gap_map.c", "libgcc_be.c")]
    sources += [os.path.join(LIB, f) for f in ("ios.c", "ipc.c", "libc.c", "mem.c", "swi_mload.c", "timer.c")]
    asm = [os.path.join(SRC, "start.s"), os.path.join(LIB, "syscalls.s"), os.path.join(LIB, "tools.s"),
           os.path.join(LIB, "direct_syscalls.s")]
    objs = []
    for src in sources + asm:
        tag = "lib_" if os.path.dirname(src) == LIB else ""
        obj = os.path.join(build, tag + os.path.splitext(os.path.basename(src))[0] + ".o")
        extra = [] if src.endswith(".c") else ["-x", "assembler-with-cpp", "-D_LANGUAGE_ASSEMBLY"]
        r = subprocess.run([gcc] + cflags + extra + ["-c", src, "-o", obj], capture_output=True, text=True)
        if r.stdout or r.stderr:
            print(r.stdout + r.stderr)
        if r.returncode:
            return r.returncode
        objs.append(obj)
    elf = os.path.join(build, "rawifi.elf")
    r = subprocess.run([gcc] + arch + ["-nostartfiles", "-nostdlib", "-static",
                                       "-Wl,-T," + os.path.join(SRC, "link.ld"), "-Wl,--gc-sections",
                                       "-Wl,-Map," + os.path.join(build, "rawifi.map"), "-o", elf]
                       + objs, capture_output=True, text=True)
    if r.stdout or r.stderr:
        print(r.stdout + r.stderr)
    if r.returncode:
        return r.returncode
    sys.path.insert(0, os.path.join(HERE, "tools"))
    import mkiosmodule

    out = os.path.join(ROOT, "release", "test_no_wifi" if NO_WIFI else "", "RAWIFI.app")
    os.makedirs(os.path.dirname(out), exist_ok=True)
    os.makedirs(os.path.dirname(out), exist_ok=True)
    data = mkiosmodule.convert(open(elf, "rb").read())
    open(out, "wb").write(data)
    print(f"built {out} ({len(data)} bytes)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
