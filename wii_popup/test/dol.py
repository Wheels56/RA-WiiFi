"""Runs a game in a separate Dolphin profile and talks to its GDB stub."""
import os,socket,subprocess,sys,time,struct
HERE=os.path.dirname(os.path.abspath(__file__)); EXE=os.environ['DOLPHIN']   # path of Dolphin.exe
GAMES={'RMCE01':os.path.join(HERE,'game','RMCE01.wbfs'),'RLGE64':r'E:\wbfs\LEGO Star Wars The Complete Saga [RLGE64]\RLGE64.wbfs'}
class Dol:
    def __init__(s,gid,port=0,ini='',dump=False,backend='D3D11',tag='',movie=None,speed=0,adapter=0):
        s.user=os.path.join(HERE,'user_'+gid+tag); s.port=port
        for d in('Config','GameSettings'): os.makedirs(os.path.join(s.user,d),exist_ok=True)
        c='[Core]\nEnableCheats = True\nWiiSDCard = False\nGFXBackend = %s\nSIDevice0 = 6\nEmulationSpeed = %s\nCPUThread = True\n[Interface]\nUsePanicHandlers = False\nConfirmStop = False\nOnScreenDisplayMessages = False\n[DSP]\nVolume = 0\nBackend = No Audio Output\n[Analytics]\nPermissionAsked = True\nEnabled = False\n[Input]\nBackgroundInput = True\n[Movie]\nDumpFrames = %s\nDumpFramesSilent = True\n[General]\n'%(backend,speed,bool(dump))
        if port: c+='GDBPort = %d\n'%port
        open(os.path.join(s.user,'Config','Dolphin.ini'),'w').write(c)
        open(os.path.join(s.user,'Config','GFX.ini'),'w').write('[Settings]\nDumpFramesAsImages = False\nUseLossless = True\nLogRenderTimeToFile = True\nInternalResolution = 1\nFrameDumpsResolutionType = 2\n[Hardware]\nAdapter = %d\nVSync = False\n[Hacks]\nXFBToTextureEnable = False\nImmediateXFBEnable = False\nSkipDuplicateXFBs = False\nVISkip = False\n'%adapter)
        open(os.path.join(s.user,'GameSettings',gid+'.ini'),'w').write(ini)
        open(os.path.join(s.user,'Config','WiimoteNew.ini'),'w').write(''.join('[Wiimote%d]\nSource = 0\n'%i for i in (1,2,3,4)))
        open(os.path.join(s.user,'Config','GCPadNew.ini'),'w').write('[GCPad1]\nDevice = DInput/0/Keyboard Mouse\nButtons/A = `timer(0.5) > 0.35`\n'.replace('`',''))
        s.p=subprocess.Popen([EXE,'-u',s.user,'-b','-e',GAMES[gid]]+(['-m',movie] if movie else []),stdout=subprocess.DEVNULL,stderr=subprocess.DEVNULL)
        if port:
            for _ in range(80):
                try: s.s=socket.create_connection(('127.0.0.1',port),2); break
                except OSError: time.sleep(.25)
            s.s.settimeout(20); s.buf=b''
    def send(s,m): s.s.sendall(b'$'+m+b'#%02x'%(sum(m)&255))
    def recv(s):
        while True:
            i=s.buf.find(b'$'); j=s.buf.find(b'#',i+1)
            if i>=0 and j>=0 and len(s.buf)>=j+3:
                r=s.buf[i+1:j]; s.buf=s.buf[j+3:]; s.s.sendall(b'+'); return r
            d=s.s.recv(65536)
            if not d: raise EOFError
            s.buf+=d
    def cmd(s,m): s.send(m); return s.recv()
    def cont(s): s.send(b'c')
    def brk(s):
        s.s.sendall(b'\x03'); r=s.recv(); s.drain(); return r
    def drain(s):
        s.s.settimeout(.4)
        try:
            while True: s.recv()
        except (socket.timeout,TimeoutError): pass
        s.s.settimeout(20); s.buf=b''
    def rd(s,a,n):
        o=b''
        while n:
            k=min(n,1400); r=s.cmd(b'm%x,%x'%(a,k)); o+=bytes.fromhex(r.decode()); a+=k; n-=k
        return o
    def wr(s,a,b): return s.cmd(b'M%x,%x:'%(a,len(b))+b.hex().encode())
    def u32(s,a): return struct.unpack('>I',s.rd(a,4))[0]
    def close(s):
        if s.p.poll() is None: s.p.terminate()
        s.p.wait(10)

def install(d,hook,gct):
    """Same layout as USB Loader GX: handler at 80001800, codes at 800022A8, hook = branch at the blr."""
    h=open(os.path.join(HERE,'gx','handler.bin'),'rb').read()
    for a,x in((0x80001800,h),(0x80001906,bytes.fromhex('8000')),(0x8000190A,bytes.fromhex('22a8')),(0x800022A8,gct)):
        for i in range(0,len(x),512): assert d.wr(a+i,x[i:i+512])==b'OK'
    assert d.u32(hook)==0x4E800020
    d.wr(hook,struct.pack('>I',0x48000000|((0x800018A8-hook)&0x3FFFFFC)))
