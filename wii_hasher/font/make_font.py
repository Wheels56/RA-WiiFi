"""Draws the app's letters: python make_font.py InterVariable.ttf  ->  ../source/font.bin
(Inter 4.1, SIL Open Font License: Inter-LICENSE.txt.) Five faces, each for a 4:3 and a 16:9 TV:
the Wii's picture is always 640 pixels wide, so on a widescreen the letters are drawn at 3/4 width.
Format, big-endian: "RAF1", u16 faces; per face: u16 glyphs, u8 line height, u8 baseline, u32 offset
of its glyph table; per glyph (sorted): u16 code, u8 w, u8 h, s8 x, s8 y, u16 advance (1/64 pixel),
u32 offset of its pixels (4 bits each, rows padded to a byte)."""
import sys,struct,os
from PIL import Image,ImageDraw,ImageFont
FACES=[(15,400),(16,400),(16,600),(20,700),(15,700)]          # size, weight: FONT_* in gfx.h
SHAPES=[1.0,640/854]                                         # 4:3, 16:9
CODES=sorted(set(list(range(32,127))+list(range(0xA1,0x180))+[0x2013,0x2014,0x2018,0x2019,0x201C,0x201D,0x2022,0x2026,0x2032,0x20AC,0x2122,0x2190,0x2191,0x2192,0x2193,0x2212,0x221E,0x2605,0x2606]))
K=8
faces=[]; pix=b''
for sx in SHAPES:
    for size,wt in FACES:
        f=ImageFont.truetype(sys.argv[1],size*K); f.set_variation_by_axes([14 if size<20 else 20,wt])
        asc=round(size*0.97); gl=[]
        for c in CODES:
            ch=chr(c); adv=f.getlength(ch)/K*sx; x0,y0,x1,y1=f.getbbox(ch,anchor='ls')
            if x1<=x0 or y1<=y0: gl.append((c,0,0,0,0,round(adv*64),0)); continue
            import math
            l=math.floor(x0*sx/K); r=math.ceil(x1*sx/K); t=math.floor(y0/K); b=math.ceil(y1/K); w,h=r-l,b-t
            big=Image.new('L',(math.ceil(w*K/sx),h*K)); ImageDraw.Draw(big).text((-l*K/sx,-t*K),ch,font=f,fill=255,anchor='ls')
            im=big.resize((w,h),Image.BOX); d=im.tobytes(); off=len(pix)
            for y in range(h):
                row=[(v*15+127)//255 for v in d[y*w:y*w+w]]+[0]
                pix+=bytes(row[i]<<4|row[i+1] for i in range(0,w,2))
            gl.append((c,w,h,l,t,round(adv*64),off))
        faces.append((round(size*1.25),asc,gl))
o=6+8*len(faces); tab=b''; head=b'RAF1'+struct.pack('>H',len(faces)); base=o+sum(12*len(g) for _,_,g in faces)
for lh,asc,g in faces:
    head+=struct.pack('>HBBI',len(g),lh,asc,o+len(tab))
    for c,w,h,x,y,a,p in g: tab+=struct.pack('>HBBbbHI',c,w,h,x,y,a,base+p)
out=head+tab+pix; open(os.path.join(os.path.dirname(os.path.abspath(__file__)),'..','source','font.bin'),'wb').write(out); print(len(out),'bytes',len(CODES),'letters')
