"""Run the ARM (big-endian) Wii build of the core under Unicorn and report any
write outside its own memory (harness RAM, MLOAD's area).

usage: python run_emu.py ELF NM_FILE RESP_DIR
"""
import bisect, glob, os, struct, sys
from unicorn import *
from unicorn.arm_const import *

elf_path, nm_path, resp_dir = sys.argv[1:4]
elf = open(elf_path, "rb").read()

# --- symbols (from nm) for naming code addresses
syms = []
for line in open(nm_path):
    p = line.split()
    if len(p) == 3 and p[1] in "tTwW":
        syms.append((int(p[0], 16) & ~1, p[2]))
syms.sort()
addrs = [a for a, _ in syms]
def name(pc):
    i = bisect.bisect_right(addrs, pc & ~1) - 1
    return f"{syms[i][1]}+0x{(pc & ~1) - syms[i][0]:X}" if i >= 0 else hex(pc)
allsyms = {}
for line in open(nm_path):
    p = line.split()
    if len(p) == 3:
        allsyms[p[2]] = int(p[0], 16)

mu = Uc(UC_ARCH_ARM, UC_MODE_ARM | UC_MODE_BIG_ENDIAN)
try:
    mu.ctl_set_cpu_model(UC_CPU_ARM_926)
except Exception as e:
    print("cpu model:", e)

REGIONS = [(0x00000000, 0x02000000, "MEM1/low memory"), (0x10000000, 0x13700000, "MEM2 below MLOAD area"),
           (0x13700000, 0x13780000, None), (0x13780000, 0x14000000, "IOS memory above MLOAD area"),
           (0x20000000, 0x20400000, None), (0x30000000, 0x30100000, "reply data")]
for lo, hi, _ in REGIONS:
    mu.mem_map(lo, hi - lo)

# --- load ELF program headers (big-endian ELF32)
e_phoff, = struct.unpack(">I", elf[28:32]); e_phentsize, e_phnum = struct.unpack(">HH", elf[42:46])
e_entry, = struct.unpack(">I", elf[24:28])
text_end = 0
for i in range(e_phnum):
    off = e_phoff + i * e_phentsize
    p_type, p_offset, p_vaddr, p_paddr, p_filesz, p_memsz, p_flags, p_align = struct.unpack(">8I", elf[off:off + 32])
    if p_type == 1 and p_filesz:
        mu.mem_write(p_vaddr, elf[p_offset:p_offset + p_filesz])
        if p_flags & 1:
            text_end = max(text_end, p_vaddr + p_filesz)
data_start = allsyms.get("__bss_start", text_end)

# --- replies: table at 0x30000000
files = sorted(glob.glob(os.path.join(resp_dir, "resp_*.bin")))
tbl = [len(files)]
at = 0x30001000
for f in files:
    d = open(f, "rb").read()
    mu.mem_write(at, d)
    tbl += [at, len(d)]
    at = (at + len(d) + 0x100) & ~0xFF
mu.mem_write(0x30000000, struct.pack(">%dI" % len(tbl), *tbl))
print("replies:", [os.path.basename(f) for f in files])

bad = []
def on_bad_write(uc, access, addr, size, value, region):
    pc = uc.reg_read(UC_ARM_REG_PC)
    lr = uc.reg_read(UC_ARM_REG_LR)
    if len(bad) < 40:
        bad.append(f"WRITE {size}B to 0x{addr:08X} ({region}) value 0x{value & 0xFFFFFFFF:X} at {name(pc)} from {name(lr)}")
for lo, hi, what in REGIONS:
    if what:
        mu.hook_add(UC_HOOK_MEM_WRITE, on_bad_write, what, lo, hi - 1)
mu.hook_add(UC_HOOK_MEM_WRITE, on_bad_write, "harness code/rodata", 0x20000000, text_end - 1)

def on_unmapped(uc, access, addr, size, value, _):
    pc = uc.reg_read(UC_ARM_REG_PC)
    print(f"UNMAPPED {'write' if access in (UC_MEM_WRITE_UNMAPPED,) else 'access'} 0x{addr:08X} size {size} at {name(pc)} lr {name(uc.reg_read(UC_ARM_REG_LR))}")
    return False
mu.hook_add(UC_HOOK_MEM_UNMAPPED | UC_HOOK_MEM_FETCH_UNMAPPED, on_unmapped)

def on_intr(uc, intno, _):
    pc = uc.reg_read(UC_ARM_REG_PC)
    print(f"interrupt {intno} at {name(pc)}")
    uc.emu_stop()
mu.hook_add(UC_HOOK_INTR, on_intr)

def rd(sym):
    return struct.unpack(">I", mu.mem_read(allsyms[sym], 4))[0]
try:
    mu.emu_start(e_entry, 0xFFFFFFFF, count=4_000_000_000)
except UcError as e:
    print("stopped:", e, "at", name(mu.reg_read(UC_ARM_REG_PC)), "lr", name(mu.reg_read(UC_ARM_REG_LR)))
print(f"stage {rd('emu_stage')} requests {rd('emu_req')} frames {rd('emu_frames')} unlocks {rd('emu_unlocks')} "
      f"| unlocked {rd('emu_ach')} logic skipped {rd('emu_skipped')} heap peak {rd('emu_heap_peak')}")
print(f"{len(bad)} stray writes" + (":" if bad else ""))
for b in bad:
    print("  " + b)
