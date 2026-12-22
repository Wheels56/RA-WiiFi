"""Builds and runs disc_test.c on the PC (needs gcc): python3 disc_test.py [drives.c] [work folder]"""
import os,re,subprocess,sys
H=os.path.dirname(os.path.abspath(__file__)); src=sys.argv[1] if len(sys.argv)>1 else H+'/../source/drives.c'
W=sys.argv[2] if len(sys.argv)>2 else H+'/../build'
s=open(src,encoding='utf-8').read(); s=s[s.index('/* ---- the disc drive'):]
s=s.replace('((volatile u32 *)0xCD806000)','regs').replace('(*(volatile u32 *)(0xC0000000u | (a)))','(*((a), &hw))').replace('(u32)dma','(u32)(uintptr_t)dma')
s=s.replace('int r;\n\tmemset(d','int r;\n\tg_id = id; memset(d').replace('int r, k;\n','int r, k;\n\tg_id = id;\n',1)
s=s.replace('HW32(0x0D8000E0) &= ~0x10u','(void)0').replace('HW32(0x0D800194) &= ~0x400u','(void)(resets++, busy = 0, regs[7] = 0, fresh = 1)').replace('HW32(0x0D800194) |= 0x400u','(void)0')
open(W+'/disc_part.h','w').write(s)
subprocess.run(['gcc','-w','-O1','-I',W,H+'/disc_test.c','-o',W+'/disc_test'],check=True); sys.exit(subprocess.run([W+'/disc_test']).returncode)
