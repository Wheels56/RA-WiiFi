"""Runs a test build of the hasher (X=-DTEST_DRIVE_ON_SD OUT=WORKDIR/testapp build.sh) in Dolphin with
make_drive.py's drive.img as its drive and F.iso as the disc: dolphin_test.py WORKDIR (env DOLPHIN).
It presses A, B and + itself and saves its screens to the drive as shotN.bin."""
import os,sys,shutil,time,glob
sys.path.insert(0,os.path.join(os.path.dirname(os.path.abspath(__file__)),'..','..','wii_popup','test')); import dol
S=sys.argv[1]; U=os.path.join(S,'user_HD_h'); shutil.rmtree(U,ignore_errors=True); os.makedirs(U+'/Load')
shutil.copy(S+'/drive.img',U+'/Load/WiiSD.raw')
iso=(S+'/F.iso').replace('\\','/')
src=open(dol.__file__).read().replace('WiiSDCard = False','WiiSDCard = True\\nWiiSDCardAllowWrites = True\\nWiiSDCardEnableFolderSync = False\\nDefaultISO = '+iso)
ns={'__file__':os.path.join(S,'x.py'),'__name__':'d2'}; exec(compile(src,'d2','exec'),ns); ns['GAMES']['HD']=S+'/testapp/boot.dol'
d=ns['Dol']('HD',adapter=1,tag='_h',speed=0)
f=U+'/Wii/shared2/rawifi.txt'
time.sleep(25); d.close(); print(open(f).read() if os.path.exists(f) else 'no table')
