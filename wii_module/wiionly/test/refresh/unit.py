import struct; from armrf import RF
bad=0
def ok(n,c):
    global bad; print('%-70s %s'%(n,'ok' if c else 'WRONG')); bad+=not c
def new(orig=0x80076ee8,h=0x9421FF58):
    m=bytearray(0x4000); m[0x30A0:0x30A4]=struct.pack('>I',orig); m[0x18A8:0x18AC]=struct.pack('>I',h)
    def wr(a,b): m[a:a+len(b)]=b
    return m,RF('rf.bin',lambda a,n: bytes(m[a:a+n]),wr)
T=lambda m: struct.unpack('>I',m[0x30A0:0x30A4])[0]
m,r=new(); t=0
for t in range(0,4990,10): r.step(t,t,1,1,1)
ok('nothing before 5 s',not r.writes)
for t in range(4990,6000,10): s=r.step(t,t,1,1,1)
w=struct.unpack('>54I',m[0x1500:0x15d8]); ok('attached once',s==(1,1) and T(m)==0x80001500)
ok('game handler kept inside',w[34]==0x3D808007 and w[35]==0x618C6EE8)
ok('only the routine and the table entry written',{a for a,v in r.writes}==set(range(0x1500,0x15d8,4))|{0x30A0})
n=len(r.writes); c=1
for t in range(6000,60000,16): c+=1; s=r.step(t,0,c,c,1)
ok('60 a second: stays',s==(1,1) and len(r.writes)==n)
for t in range(60000,90000,10): s=r.step(t,t-60000,c,c,1)
ok('long stop: not written again',len(r.writes)==n)
m[0x30A0:0x30A4]=struct.pack('>I',0x80076ee8)
for t in range(90000,96000,10): s=r.step(t,t-60000,c,c,1)
ok('entry lost: put back',s==(1,2) and T(m)==0x80001500)
for t in range(96000,99990,11): c+=1; s=r.step(t,0,c,c,1)
ok('91 a second: taken out, for good',s[0]==2 and T(m)==0x80076ee8); n=len(r.writes)
for t in range(100000,130000,10): r.step(t,t-100000,c,c,1)
ok('... stays out',len(r.writes)==n)
m,r=new()
for t in range(0,30000,10): r.step(t,t,900,900,1)
ok('game whose own hook runs, long loading screen: nothing',not r.writes)
for a in(dict(orig=0),dict(orig=0x80001500),dict(orig=0x90000000),dict(h=0)):
    m,r=new(**a)
    for t in range(0,30000,10): r.step(t,t,0,0,1)
    ok('nothing for %s'%{k:hex(v) for k,v in a.items()},not r.writes)
m,r=new()
for t in range(0,30000,10): r.step(t,t,0,0,0)
ok('no icon code or cheats: nothing',not r.writes)
print(bad,'wrong')
