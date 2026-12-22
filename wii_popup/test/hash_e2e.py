import os,struct,shutil,time,subprocess,glob,dol
U=os.path.join(dol.HERE,'user_HASH_h'); shutil.rmtree(U,ignore_errors=True); sync=os.path.join(U,'Load','WiiSDSync'); os.makedirs(sync+'/wbfs'); os.makedirs(sync+'/codes')
rd=lambda f:open(f,'rb').read()
old=bytes.fromhex('00d0c0de00d0c0dec0000000000000033d60c000818b2ff8398c0001918b2ff84e80002060000000f000000000000000')
user=bytes.fromhex('00d0c0de00d0c0de0438000060000000f000000000000000')
files={'TSTA01':None,'TSTB01':old,'TSTC01':rd('demo.gct'),'TSTD01':user,'TSTE01':rd('ct.gct'),'TSTF01':rd('final.gct')}
for k,v in files.items():
    b=bytearray(0x60000); b[0:6]=k.encode(); struct.pack_into('>I',b,0x18,0x5D1C9EA3)
    struct.pack_into('>II',b,0x40000,1,0x40020>>2); struct.pack_into('>II',b,0x40020,0x50000>>2,0)
    open(sync+'/wbfs/'+k+'.iso','wb').write(b)
    if v is not None: open(sync+'/codes/'+k+'.gct','wb').write(v)
dol.GAMES['HASH']=os.path.join(dol.HERE,'hasher.dol')
src=open('dol.py').read().replace('WiiSDCard = False','WiiSDCard = True\\nWiiSDCardAllowWrites = True\\nWiiSDCardEnableFolderSync = True'); ns={'__file__':dol.__file__,'__name__':'d2'}; exec(compile(src,'d2','exec'),ns); ns['GAMES']['HASH']=dol.GAMES['HASH']
d=ns['Dol']('HASH',dump=True,adapter=1,tag='_h',speed=1.0)
try: time.sleep(28)
finally: d.close()
import cv2,numpy as np
f=[]; av=glob.glob(U+'/Dump/Frames/*.avi'); print(av and os.path.getsize(av[0]))
if av:
    c=cv2.VideoCapture(av[0])
    while True:
        ok,im=c.read()
        if not ok: break
        f.append(im)
    best=max(f,key=lambda x:(x>100).sum()); cv2.imwrite('hash.png',best); print(len(f))
print(glob.glob(U+'/Load/*'))
