"""race.py new|old seconds: runs Mario Kart at full speed with the scripted player, popup every 500 pictures."""
import time,sys,struct,glob,shutil,re,os,dol
from PIL import Image
kind,secs=sys.argv[1],int(sys.argv[2]); gid='RMCE01'; hook=0x801baa80; base=0x800022B8
b=open(kind+'.bin','rb').read(); b+=bytes(-len(b)%4); assert base+len(b)<0x80002FF8
fd='user_%s_%s/Dump/Frames'%(gid,kind); shutil.rmtree(fd,ignore_errors=True)
d=dol.Dol(gid,port=55432,adapter=1,dump=True,tag='_'+kind,movie=None)
try:
    d.cmd(b'?'); assert d.u32(hook)==0x4E800020
    for i in range(0,len(b),512): assert d.wr(base+i,b[i:i+512])==b'OK'
    d.wr(hook,struct.pack('>I',0x48000000|((base-hook)&0x3FFFFFC))); d.send(b'c'); time.sleep(.5); d.s.close()
    time.sleep(secs); v=open('user_%s_%s/Logs/render_times.txt'%(gid,kind)).read().split(); print(len(v),'presents, last ms',v[-3:]); print('still running:',d.p.poll() is None)
finally: d.close()
import cv2,numpy as np
fs=[f for f in sorted(glob.glob(fd+'/*'),key=os.path.getmtime) if os.path.getsize(f)>50000]; print(kind,[(os.path.basename(f)[-22:],os.path.getsize(f)>>20) for f in fs])
def cls(g):
    g=g.astype(int); near=lambda c,t=60: (np.abs(g-c).sum(2)<t).sum()       # BGR
    gold=near([20,176,246])+near([16,120,222]); green=near([82,188,62])+near([58,134,28]); k=near([16,16,16]); w=near([255,255,255],40)
    return 'T' if gold>400 and k>250 else 'C' if green>250 and k>200 else 'L' if sum(near([v,v,v],14)>=4 for v in [round((0x50+i*0x13-16)*1.164) for i in range(8)])>=6 and near([75,75,75],14)>=16 else '-'
# popup present: compare the capsule's own pixels (left circle rim + white body) at its resting place
fr=[];thumb=[];n=0
for f in fs:
    c=cv2.VideoCapture(f)
    while True:
        ok,im=c.read()
        if not ok: break
        n+=1; h,w=im.shape[:2]
        reg=im[h-28-48:h-28,w-28-48-4:w-28+4]
        fr.append(cls(reg)); 
        if n%400==200: cv2.imwrite('shot_%05d.png'%n,im)
        if n%25==0: thumb.append(cv2.resize(im,(304,228)))
runs=[];s=0
for i in range(1,len(fr)+1):
    if i==len(fr) or fr[i]!=fr[s]: runs.append((fr[s],i-s)); s=i
print(kind,'frames',n,'runs (shown?, frames):',runs[:60],'...' if len(runs)>60 else '')
if thumb:
    T=[thumb[i*(len(thumb)-1)//19] for i in range(20)]; cv2.imwrite('race_%s.png'%kind,np.vstack([np.hstack(T[r*5:r*5+5]) for r in range(4)]))
