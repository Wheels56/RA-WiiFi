/* test only: stands in for the TV's beam. D: 0 line, 1 samples, 2 good, 3 min, 4 max, 5 marker address, 6 marker overwritten, 7 marker checks, 8 inner handler, 9 refreshes, 10 icon address, 11 colour, 12 need */
typedef unsigned u32; typedef volatile unsigned short v16;
#define D ((volatile u32*)0xC0001480)
#define R(o) (*(v16*)(0xCC002000+(o)))
void tv(u32 a, void *c){
  u32 s=R(0x3c)&0x8000,x,y,n=0,v; volatile u32*p;
  if(s){ R(0x3c)=0;
    if(D[13]&&!D[15]){ p=(volatile u32*)D[10]; for(y=0;y<48;y++) for(x=0;x<24;x++) p[y*320+x]=0x10801080; D[15]=1; R(0x3e)=1; R(0x3c)=0x1000|((R(0x2c)&0x7ff)+D[14]-D[13]); return; }
    D[15]=0;
    p=(volatile u32*)D[10];
    if(p){ for(y=0;y<24;y++) for(x=0;x<24;x++) n+=p[y*640+x]==D[11];   /* 640 words = 2 lines of 1280 */
      D[1]++; if(n>=D[12])D[2]++; if(n<D[3])D[3]=n; if(n>D[4])D[4]=n; }
    if(D[5]){ D[7]++; if(*(volatile u32*)D[5]!=0x51525354)D[6]++; }
  }
  if((R(0x30)|R(0x34)|R(0x38))&0x8000){
    v=(R(0x30)|R(0x34))&0x8000;
    if(v&&D[16]){ x=(((R(0x30)&0x8000)?R(0x30):R(0x34))&0x7ff)+D[16]; while((R(0x2c)&0x7ff)<x); }
    x=((R(0x30)&0x8000)?R(0x30):R(0x34))&0x7ff;
    ((void(*)(u32,void*))D[8])(a,c);
    if(v){ D[9]++; if(D[5])*(volatile u32*)D[5]=0x51525354; R(0x3e)=1; R(0x3c)=0x1000|(x+(D[13]?D[13]:D[0])); }
  }
}
