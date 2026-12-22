import struct,glob
for f in glob.glob('dol/*_ram.bin'):
    b=open(f,'rb').read(); pat=struct.pack('>4I',0x7CE33B78,0x38870034,0x38A70038,0x38C7004C); i=-1
    print(f,'low area 1800-3000 zero:',not any(b[0x1800:0x3000]))
    while (i:=b.find(pat,i+1))>=0:
        j=i
        while b[j:j+4]!=b'\x4e\x80\x00\x20': j+=4
        k=i
        while b[k-4:k]!=b'\x4e\x80\x00\x20': k-=4
        n='dol/%s_fn_%08x'%(f[4:10],0x80000000+k); open(n+'.bin','wb').write(b[k:j+4]); print(n,'hook blr %08x pattern %08x'%(0x80000000+j,0x80000000+i))
