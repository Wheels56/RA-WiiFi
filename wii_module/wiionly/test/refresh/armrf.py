"""the module's compiled rf_step, against any game memory (rd(a,n), wr(a,bytes))"""
from unicorn import *; from unicorn.arm_const import *
import struct
class RF:
    def __init__(s,path,rd,wr):
        s.rd,s.wr=rd,wr; s.writes=[]; u=s.u=Uc(UC_ARCH_ARM,UC_MODE_ARM|UC_MODE_BIG_ENDIAN)
        u.mem_map(0x10000000,0x20000); u.mem_map(0,0x10000); u.mem_write(0x10000000,open(path,'rb').read())
        for a in(0x10008000,0x10008100): u.mem_write(a,bytes.fromhex('e12fff1e'))
        s.buf={}
        u.hook_add(UC_HOOK_CODE,lambda u,a,n,x: u.mem_write(u.reg_read(UC_ARM_REG_R0),s.rd(u.reg_read(UC_ARM_REG_R0),32)),begin=0x10008000,end=0x10008000)
        u.hook_add(UC_HOOK_CODE,lambda u,a,n,x: s.flush(u.reg_read(UC_ARM_REG_R0)),begin=0x10008100,end=0x10008100)
        u.hook_add(UC_HOOK_MEM_WRITE,lambda u,t,a,n,v,x: s.writes.append((a,v&0xffffffff)),begin=0,end=0xffff)
    def flush(s,a): s.wr(a,bytes(s.u.mem_read(a,32)))
    def step(s,*a):
        u=s.u
        for r,v in zip((UC_ARM_REG_R0,UC_ARM_REG_R1,UC_ARM_REG_R2,UC_ARM_REG_R3),a): u.reg_write(r,v&0xffffffff)
        u.reg_write(UC_ARM_REG_SP,0x10018000); u.mem_write(0x10018000,struct.pack('>I',a[4])); u.reg_write(UC_ARM_REG_LR,0x1001F000)
        u.emu_start(0x10000000,0x1001F000); r=u.reg_read(UC_ARM_REG_R0); return r>>8,r&255
