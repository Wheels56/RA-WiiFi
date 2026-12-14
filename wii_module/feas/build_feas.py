"""Build the feasibility test module: ../../release/feasibility/RAWIFI.app
usage: python build_feas.py   (same compiler lookup as ../build.py)"""
import datetime, glob, os, subprocess, sys
HERE = os.path.dirname(os.path.abspath(__file__))
MOD = os.path.abspath(os.path.join(HERE, ".."))
ROOT = os.path.abspath(os.path.join(MOD, ".."))
SRC, LIB = os.path.join(MOD, "source"), os.path.join(MOD, "cios-lib")
BEAR = os.path.join(ROOT, "third_party", "bearssl")
sys.path.insert(0, MOD)
from build import find_gcc

GAP = "--gap" in sys.argv          # gap test (memory the module could use beyond its 144 KB)
MAP = "--map" in sys.argv          # gap test D: map the two gaps beside this module into the page table
SEG = "--seg" in sys.argv          # ... and declare 0x13C40000-0x13CC0000 as one more segment of this module
EXE_LEN = int(os.environ.get("FEAS_EXE_LEN", "0x14000"), 16)   # code; the rest of the 144 KB gap is RAM
GAP_START, GAP_END = 0x136DC000, 0x13700000

LD = """OUTPUT_FORMAT("elf32-bigarm")
OUTPUT_ARCH(arm)
ENTRY(_start)
MEMORY {
	table	: ORIGIN = 0x0, LENGTH = 0x4000
	exe(rwx): ORIGIN = 0x%X, LENGTH = 0x%X
	ram(rw)	: ORIGIN = 0x%X, LENGTH = 0x%X
%s}
__exe_start_phys__ = 0x%X;
__ram_start_phys__ = 0x%X;
SECTIONS {
	.ios_info_table : { KEEP (*(.ios_info_table)) } > table
	.init : AT (__exe_start_phys__) { *(.init) . = ALIGN(4); } > exe
	.text : { *(.text*) *(.gnu.warning) *(.gnu.linkonce.t.*) *(.glue_7) *(.glue_7t) . = ALIGN(4); __exe_end = .; } > exe
	.data : AT (__ram_start_phys__) { *(.data*) *(.gnu.linkonce.d.*) . = ALIGN(4); } > ram
	.rodata : { *(.rodata) *(.rodata.*) *(.gnu.linkonce.r.*) . = ALIGN(4); } > ram
	.bss : { *(.dynsbss) *(.bss*) *(COMMON) KEEP(*(.ios_bss)) . = ALIGN(4); __ram_end = .; } > ram
%s}
__exe_used__ = ABSOLUTE(__exe_end - 0x%X);
__ram_used__ = ABSOLUTE(__ram_end - 0x%X);
"""


def main() -> int:
    gcc = find_gcc()
    build = os.path.join(MOD, "build", "feas")
    os.makedirs(build, exist_ok=True)
    ram = GAP_START + EXE_LEN
    ld = os.path.join(build, "feas.ld")
    seg_mem = "\tgap(rw)\t: ORIGIN = 0x13C40000, LENGTH = 0x80000\n" if SEG else ""
    seg_sec = ("\t.gapmem : AT (0x13C40000) { KEEP(*(.gapmem)) } > gap\n"
               "\t.gapbss : { KEEP(*(.gapbss)) } > gap\n") if SEG else ""
    open(ld, "w").write(LD % (GAP_START, EXE_LEN, ram, GAP_END - ram, seg_mem, GAP_START, ram, seg_sec, GAP_START, ram))
    today = datetime.datetime.now(datetime.timezone.utc)
    days = today.date().toordinal() + 364
    arch = ["-mcpu=arm926ej-s", "-mthumb", "-mthumb-interwork", "-mbig-endian", "-mfloat-abi=soft"]
    common = arch + ["-Os", "-ffreestanding", "-fno-builtin", "-fomit-frame-pointer", "-ffunction-sections",
                     "-fdata-sections", "-fno-common", "-fno-strict-aliasing", "-fno-jump-tables", "-w"]
    bear_defs = ["-D%s=0" % d for d in ("BR_USE_URANDOM", "BR_USE_WIN32_RAND", "BR_USE_UNIX_TIME", "BR_USE_WIN32_TIME",
                                        "BR_RDRAND", "BR_AES_X86NI", "BR_SSE2", "BR_POWER8", "BR_amd64", "BR_i386",
                                        "BR_BE_UNALIGNED", "BR_LE_UNALIGNED", "BR_64", "BR_ARMEL_CORTEXM_GCC",
                                        "BR_INT128", "BR_UMUL128")]
    inc = ["-I", SRC, "-I", LIB, "-I", HERE, "-I", os.path.join(BEAR, "inc"), "-I", os.path.join(BEAR, "src")]
    jobs = []
    for f in glob.glob(os.path.join(BEAR, "src", "**", "*.c"), recursive=True):
        sub = os.path.basename(os.path.dirname(f))
        # number crunching in ARM mode: Thumb-1 has no 32x32->64 multiply
        mode = ["-marm"] if sub in ("ec", "int", "mac", "symcipher", "hash") else []
        jobs.append((f, "bear_" + os.path.splitext(os.path.basename(f))[0], ["-std=gnu99"] + bear_defs + mode))
    gapdefs = (["-DFEAS_GAP=1"] if GAP or MAP else []) + (["-DFEAS_GAP_MAP=1"] if MAP else []) + (["-DFEAS_GAP_SEGMENT=1"] if SEG else [])
    for f in ("feas.c", "ra_tls.c"):
        jobs.append((os.path.join(HERE, f), os.path.splitext(f)[0],
                     ["-std=gnu99"] + gapdefs + [ "-DFEAS_DAYS=%du" % days, "-DFEAS_SECS=%du" % (today.hour * 3600)] + bear_defs))
    for f in ("vi.c", "libgcc_be.c"):
        jobs.append((os.path.join(SRC, f), os.path.splitext(f)[0], ["-std=gnu89"]))
    for f in ("ios.c", "ipc.c", "libc.c", "mem.c", "swi_mload.c", "timer.c"):
        jobs.append((os.path.join(LIB, f), "lib_" + os.path.splitext(f)[0], ["-std=gnu89"]))
    for f in (os.path.join(SRC, "start.s"), os.path.join(LIB, "syscalls.s"), os.path.join(LIB, "tools.s"),
              os.path.join(LIB, "direct_syscalls.s")):
        jobs.append((f, "asm_" + os.path.splitext(os.path.basename(f))[0], ["-x", "assembler-with-cpp", "-D_LANGUAGE_ASSEMBLY"]))
    if SEG:
        jobs.append((os.path.join(HERE, "gap_mem.s"), "asm_gap_mem", ["-x", "assembler-with-cpp"]))
    objs, procs = [], []
    for src, name, extra in jobs:
        obj = os.path.join(build, name + ".o")
        objs.append(obj)
        procs.append((src, subprocess.Popen([gcc] + common + inc + extra + ["-c", src, "-o", obj],
                                            stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)))
        if len(procs) >= 8:
            s, p = procs.pop(0)
            out = p.communicate()[0]
            if p.returncode:
                print(s, out); return 1
    for s, p in procs:
        out = p.communicate()[0]
        if p.returncode:
            print(s, out); return 1
    elf = os.path.join(build, "feas.elf")
    rsp = os.path.join(build, "objs.rsp")
    open(rsp, "w").write("\n".join('"%s"' % o.replace("\\", "/") for o in objs))
    r = subprocess.run([gcc] + arch + ["-nostartfiles", "-nostdlib", "-static", "-Wl,-T," + ld, "-Wl,--gc-sections",
                                       "-Wl,-Map," + os.path.join(build, "feas.map"), "-o", elf, "@" + rsp],
                       capture_output=True, text=True)
    if r.stdout or r.stderr:
        print((r.stdout + r.stderr)[-4000:])
    if r.returncode:
        return r.returncode
    sys.path.insert(0, os.path.join(MOD, "tools"))
    import mkiosmodule
    sub = "feasibility" + ("_gapF" if MAP else "_gap" if GAP and SEG else "_gap_noseg" if GAP else "")
    out = os.path.join(ROOT, "release", sub, "RAWIFI.app")
    os.makedirs(os.path.dirname(out), exist_ok=True)
    data = mkiosmodule.convert(open(elf, "rb").read())
    open(out, "wb").write(data)
    print(f"built {out} ({len(data)} bytes), exe region 0x{EXE_LEN:X}, date day {days}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
