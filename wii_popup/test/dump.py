import sys,time,dol
gid,port,wait=sys.argv[1],int(sys.argv[2]),int(sys.argv[3])
d=dol.Dol(gid,port)
try:
    d.cmd(b'?'); d.cont(); time.sleep(wait); print(gid,'brk',d.brk()[:40],flush=True)
    t=time.time(); o=[]; a=0x80000000
    while a<0x80480000 and time.time()-t<30: o.append(d.rd(a,0x4000)); a+=0x4000
    b=b''.join(o); open('dol/%s_ram.bin'%gid,'wb').write(b); print('ram %x'%len(b),b[:6],round(time.time()-t,1),'s')
finally: d.close()
