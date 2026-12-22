import struct
from unicorn import *; from unicorn.arm_const import *
E=open('scan_t.elf','rb').read(); sy={l.split()[2]:int(l.split()[0],16) for l in open('scan_t.nm') if len(l.split())==3}
def scan(low):            # low = bytes for physical 0x1800..0x3000
    mu=Uc(UC_ARCH_ARM,UC_MODE_ARM|UC_MODE_BIG_ENDIAN)
    try: mu.ctl_set_cpu_model(UC_CPU_ARM_926)
    except Exception: pass
    mu.mem_map(0,0x10000); mu.mem_map(0x20000000,0x40000)
    po,=struct.unpack_from('>I',E,28); n,=struct.unpack_from('>H',E,44)
    for i in range(n):
        t,o,v,p,fs,ms=struct.unpack_from('>6I',E,po+32*i)
        if t==1 and fs and 0x20000000<=v<0x20040000: mu.mem_write(v,E[o:o+fs])
    mu.mem_write(0x1800,low); mu.reg_write(UC_ARM_REG_SP,0x2003F000); mu.reg_write(UC_ARM_REG_LR,0x20030001)
    mu.emu_start(sy['entry']|1,0x20030000,count=3000000)
    return struct.unpack('>2I',bytes(mu.mem_read(sy['out'],8)))
