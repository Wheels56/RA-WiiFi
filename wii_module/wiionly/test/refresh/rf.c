typedef unsigned int u32;
extern void fresh(u32), flush(u32);
#define RF_RD(a) (*(volatile u32*)(a))
#define RF_WR(a,v) (*(volatile u32*)(a)=(v))
#define RF_FRESH(a) fresh(a)
#define RF_FLUSH(a) flush(a)
#include "wo_refresh.h"
__attribute__((section(".first"))) u32 go(u32 now,u32 still,u32 count,u32 runs,u32 ready){ rf_step(now,still,count,runs,ready); return rf.state<<8|rf.puts; }
