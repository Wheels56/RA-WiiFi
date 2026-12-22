import time,struct,glob,shutil,dol,scan_emu,numpy as np,cv2
from scan_emu import scan
g=open('final.gct','rb').read(); assert (0x22A8+g.index(b'RAWiiPop'))%32==0
def low(b): r=bytearray(0x1800); r[0xAA8:0xAA8+len(b)]=b; return bytes(r)
end=bytes.fromhex('f000000000000000'); cheat=bytes.fromhex('0438000060000000'); old=bytes.fromhex('00d0c0de00d0c0dec0000000000000033d60c000818b2ff8398c0001918b2ff84e80002060000000')
bad=bytearray(g); bad[200]^=1
for n,b,w in(('fresh file',g,1),('old counter',old+end,1),('empty list',g[:8]+end,1),('no codes',b'',0),('one bit changed',bytes(bad),2),('ours + a cheat',g[:-8]+cheat+end,2),('counter + a cheat',old+cheat+end,2),('a cheat only',g[:8]+cheat+end,2)):
    r=scan(low(b)); print('%-18s result %d icons %x %s'%(n,*r,'ok' if r[0]==w else 'WRONG'))
fd='user_RMCE01_new/Dump/Frames'; shutil.rmtree(fd,ignore_errors=True)
d=dol.Dol('RMCE01',port=55432,adapter=1,dump=True,tag='_new'); seen=[]
try:
    d.cmd(b'?'); dol.install(d,0x801baa80,g); d.cont(); time.sleep(9); n=0
    for kind,name,sec in((0,'nothing yet',0),(1,'loading',5),(2,'check',5),(3,'trophy',5),(3,'trophy again',4),(0,'none',2)):
        d.brk(); m=d.rd(0x80001800,0x1800); r=scan(m); a=0x80000000+r[1]
        if sec: n+=1; d.wr(a+8,struct.pack('>I',n<<8|kind))
        d.cont(); time.sleep(sec); d.brk(); s=struct.unpack('>16I',d.rd(a,64)); r2=scan(d.rd(0x80001800,0x1800))
        print('%-13s scan %d at %x | cmd %x showing icon %d, drawn %d | scan while running %d'%(name,r[0],r[1],s[2],s[14],s[11],r2[0]),flush=True); d.cont()
finally: d.close()
o=[]; c=cv2.VideoCapture(glob.glob(fd+'/*.avi')[0]); f=[]
while True:
    ok,im=c.read()
    if not ok: break
    f.append(im)
h,w=f[0].shape[:2]; print('frames',len(f)); pick=[f[int(i)] for i in np.linspace(0,len(f)-2,16)]
cv2.imwrite('close.png',np.vstack([np.hstack([cv2.resize(x[h-150:,w-200:],None,fx=1.6,fy=1.6,interpolation=0) for x in pick[r*8:r*8+8]]) for r in range(2)]))
