"""The chime in Unicorn: what it calls, what it sends, how it sounds. Needs dol/RMCE01_ram.bin (dump.py) in the current folder."""
import os,struct,wave,sys,numpy as np
from unicorn import *; from unicorn.ppc_const import *
R=os.path.join(os.path.dirname(os.path.abspath(__file__)),'..','..')
g=open(os.path.join(R,'wii_popup','popup.gct'),'rb').read(); B=0x800022A8; code=B+16; m=B+g.index(b'RAWiiPop')
ram=bytearray(open('dol/RMCE01_ram.bin','rb').read()); ram[0x22A8:0x22A8+len(g)]=g
mu=Uc(UC_ARCH_PPC,UC_MODE_PPC32|UC_MODE_BIG_ENDIAN); mu.mem_map(0x80000000,0x1800000); mu.mem_write(0x80000000,bytes(ram))
mu.mem_map(0xCC000000,0x10000)
# stand-ins for the game's functions
def mr(r,v): mu.reg_write(UC_PPC_REG_0+r,v)
rr=lambda r:mu.reg_read(UC_PPC_REG_0+r)
pk=[]; log=[]; st={'on':0,'busy':0}; FN={}
def hook(u,a,s,_):
    if a in FN:
        v=FN[a](); mr(3,v&0xffffffff); mr(1,rr(1)+FR.get(a,0)); u.reg_write(UC_PPC_REG_PC,u.reg_read(UC_PPC_REG_LR))
C,E,S,CS,P=0x801c1794,0x801c174c,0x801c2ff0,0x801c2f68,0x801a0840
FR={C:0x600,S:0x80}   # (caught after their first instruction, which the chime replaces while it plays)
def ctl(): c=rr(4); log.append(('control',rr(3),c)); st['on']=1 if c==1 else 0 if c==0 else st['on']; return 0
def alarm(): log.append(('alarm',hex(rr(3)),rr(5),rr(6),rr(7),rr(8),hex(rr(9)))); st['h']=rr(9); st['a']=rr(3); return 0
def cancel(): log.append(('cancel',hex(rr(3)))); return 0
def snd(): pk.append((rr(3),rr(5),bytes(mu.mem_read(rr(4),20)))); return 0
FN.update({C:ctl,E:lambda:st['on'],S:snd,CS:lambda:0 if st['busy'] else 1,P:alarm,P+0x84:cancel})
for a in FN: mu.hook_add(UC_HOOK_CODE,hook,begin=a,end=a)
print('find:',end=' ')
W=lambda i:struct.unpack('>I',mu.mem_read(m+4*i,4))[0]
def call(pc,r3=0,n=3000000):
    mr(1,0x80700000); mr(3,r3); mr(13,0x80380000); mu.reg_write(UC_PPC_REG_LR,0x80001000); mu.emu_start(pc,0x80001000,count=n); assert mu.reg_read(UC_PPC_REG_PC)==0x80001000,hex(mu.reg_read(UC_PPC_REG_PC))
mu.mem_map(0xC0000000,0x1800000)
F='magic1 magic2 cmd pad s1 s2 at1 at2 started next scan cur t0 icon'.split()+['al%d'%i for i in range(12)]+'control enabled send can_send periodic wait packet flags pred size'.split()
def S_():
    s=dict(zip(F,struct.unpack('>%dI'%len(F),mu.mem_read(m,4*len(F))))); s['step']=s['flags']>>24; s['hush']=s['flags']>>8&255; return s
word=lambda a:struct.unpack('>I',mu.mem_read(a,4))[0]
unmuted=lambda:(word(C-4),word(S-4))==(0x9421FA00,0x9421FF80)
def frame(): call(code)
for i in range(37): frame()
s=S_(); print({k:hex(s[k]) for k in('next','control','enabled','send','can_send','periodic')})
def chime(num,ticks=(3,2)):
    pk.clear(); log.clear(); mu.mem_write(0xC0000000+(m+8-0x80000000),struct.pack('>I',num<<8|3)); k=0
    for f in range(330):
        frame()
        if S_()['step']==2:
            for _ in range(ticks[f%2]): call(st['h'],st['a']); k+=1
    s=S_(); assert unmuted(),'the game stays muted'; return s,k
def decode(b):
    T=[230,230,230,230,307,409,512,614]; p,z,o=0,127,[]
    for c in b:
        for n in(c>>4,c&15):
            d=z*(2*(n&7)+1)//8; p=max(-32768,min(32767,p-d if n&8 else p+d)); z=max(127,min(24576,z*T[n&7]>>8)); o.append(p)
    return np.array(o,float)
s,k=chime(1); d1=b''.join(x[2] for x in pk); print('packets',len(pk),{x[:2] for x in pk},'ticks',k); print(log); print('end step',s['step'],'pred',hex(s['pred']),'size',s['size'])
open('uni_packets.bin','wb').write(d1); a=decode(d1); a0=a; pk0=list(pk)
s2,_=chime(2); d2=b''.join(x[2] for x in pk); b=decode(d2); print('second chime: packets',len(pk),'same bytes',d1==d2)
st['on']=1; s3,_=chime(3); print('speaker already on by the game:',log,'packets',len(pk)); st['on']=0
FN[C]=lambda:(log.append(('control refused',rr(4))),-1)[1]; s4,_=chime(4); print('no remote:',log,'packets',len(pk),'step',s4['step']); FN[C]=ctl
# goes away part-way
n0=[0]
def cs(): n0[0]+=1; return 1 if n0[0]<50 else 0
FN[CS]=cs; s5,_=chime(5); print('remote lost part-way: packets',len(pk),'log',[x[0] for x in log],'step',s5['step']); FN[CS]=lambda:1
s6,_=chime(6); d6=decode(b''.join(x[2] for x in pk)); print('next chime after that: packets',len(pk),'corr with first %.4f'%np.corrcoef(d6,a)[0,1])
# against the approved sample's definition
N=[(1046.5,0,.12),(1318.5,.085,.12),(1568,.17,.12),(2093,.255,.7)]; n=6000; ref=np.zeros(n)
for f,at,ln in N:
    for ff,dec,v in((f,5,1),(2*f,11,.35)):
        if ff>=2900: continue
        t=np.arange(n)/6000-at; on=(t>=0)&(t<ln); t=np.where(on,t,0); ref+=v*np.sin(2*np.pi*ff*t)*np.exp(-t*dec)*on*np.minimum(1,t*400)*np.minimum(1,np.maximum(0,ln-t)*150)
ref*=.85*32767/abs(ref).max(); a=a[160:160+n]; print('peak',a.min(),a.max(),'end level',abs(a[-60:]).max())
for x,y in((0,500),(520,1000),(1030,1500),(1540,3000),(3000,5500)):
    H=lambda z:np.argmax(np.abs(np.fft.rfft((z[x:y]-z[x:y].mean())*np.hanning(y-x),6000))); print(x,y,'Hz approved/new',H(ref),H(a),'loudness',int(ref[x:y].std()),int(a[x:y].std()))
w=wave.open('chime_from_code.wav','wb'); w.setnchannels(1); w.setsampwidth(2); w.setframerate(6000); w.writeframes(a.astype('<i2').tobytes()); w.close()
# the game plays its own sound all the time, and starts a new one (command 4: resets the decoder) in the middle
def game(num,play=None):
    pk.clear(); log.clear(); mu.mem_write(0xC0000000+(m+8-0x80000000),struct.pack('>I',num<<8|3)); mu.mem_write(0x80701000,b'\x77'*20)
    k=0; during=0; got=[]; r=[]; resets=[]
    for f in range(330):
        frame()
        if S_()['step']==2:
            for _ in range((3,2)[f%2]):
                call(st['h'],st['a']); k+=1
                n=len(pk); mr(4,0x80701000); mr(5,20); call(S-4,0); r.append(rr(3)); during+=len(pk)-n
                if k==play: mr(4,4); mr(5,0); call(C-4,0); resets.append(len(pk))
        elif f>300: n=len(pk); mr(4,0x80701000); mr(5,20); call(S-4,0); got.append(len(pk)-n)
    assert unmuted(); ours=[x for x in pk if x[2]!=b'\x77'*20]
    return ours,during,set(r),set(got),resets
st['on']=1; o,during,r,after,_=game(7)
print('game sending all the time: our packets',len(o),'game packets let through',during,'the game is told',r,'after the chime each gets through',after,'same chime',b''.join(x[2] for x in o)==b''.join(x[2] for x in pk0))
def decode_reset(o,at):
    # the remote's own decoder, reset when the game's "play" arrives (a packet early or late, too)
    T=[230,230,230,230,307,409,512,614]; p,z,out=0,127,[]
    for i,x in enumerate(o):
        if i==at: p,z=0,127
        for c in x[2]:
            for n in(c>>4,c&15):
                d=z*(2*(n&7)+1)//8; p=max(-32768,min(32767,p-d if n&8 else p+d)); z=max(127,min(24576,z*T[n&7]>>8)); out.append(p)
    return np.array(out,float)
o,during,r,after,rs=game(11,play=60)
for late in(0,1,2,3): q=decode_reset(o,rs[0]+late); lo=(rs[0]+4)*40; print('a new game sound mid-chime, taken by the remote',late,'packets later: rest of the chime right %.4f'%np.corrcoef(q[lo:lo+2500],a0[lo:lo+2500])[0,1],'level %.3f'%(q[lo:lo+2500].std()/a0[lo:lo+2500].std()))
st['on']=0
FN[CS]=lambda:1; FN[S]=snd; cnt=[0]; mx=[0]
def tally(u,a,s,_): cnt[0]+=1
h=mu.hook_add(UC_HOOK_CODE,tally,begin=0x80001800,end=0x80003000)
mu.mem_write(0xC0000000+(m+8-0x80000000),struct.pack('>I',8<<8|3)); T=[]
for f in range(110):
    cnt[0]=0; frame(); T.append(('frame',cnt[0]))
    if S_()['step']==2:
        for _ in range(3): cnt[0]=0; call(st['h'],st['a']); T.append(('tick',cnt[0]))
print('most instructions: per timer tick',max(x for k,x in T if k=='tick'),'per frame',max(x for k,x in T if k=='frame'))
# a remote that takes 50 frames to say its speaker is on
sl=[0]
def slow_ctl():
    v=ctl()
    if rr(4)==1: st['on']=0; sl[0]=50
    return v
def slow_on():
    sl[0]-=1
    if sl[0]==0: st['on']=1
    return st['on']
st['on']=0; FN[C]=slow_ctl; FN[E]=slow_on; s9,_=chime(9); print('slow remote: packets',len(pk),[x[:3] for x in log if x[0]=='control'],'step',s9['step'],'sound right %.4f'%np.corrcoef(decode(b''.join(x[2] for x in pk)),d6)[0,1])
FN[C]=ctl; FN[E]=lambda:0; s10,_=chime(10); print('remote never answers: packets',len(pk),'step',s10['step'],log)
