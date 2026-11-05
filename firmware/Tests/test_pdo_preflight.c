#include "asda_a2_pdo.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

typedef struct {
 uint32_t comm[8][6],map[8][5];
 unsigned reads,writes,fail_read,fail_write,bad_readback;
 bool concurrent_change;
} Drive;
static int slot(uint16_t i,bool *map) {
 if(i>=0x1400 && i<=0x1403){*map=false;return i-0x1400;}
 if(i>=0x1800 && i<=0x1803){*map=false;return i-0x1800+4;}
 if(i>=0x1600 && i<=0x1603){*map=true;return i-0x1600;}
 if(i>=0x1A00 && i<=0x1A03){*map=true;return i-0x1A00+4;}
 return -1;
}
static bool read_obj(void *ctx,uint16_t i,uint8_t s,uint8_t n,uint32_t *v) {
 Drive *d=ctx;bool m=false;int k=slot(i,&m);assert(k>=0);++d->reads;
 if(d->fail_read==d->reads)return false;
 if(m){assert(s<5 && n==(s?4:1));*v=d->map[k][s];}
 else {assert(s<6 && n==(s==1?4:s==2?1:2));*v=d->comm[k][s];}
 if(d->bad_readback && d->writes==d->bad_readback){*v^=1;d->bad_readback=0;}
 if(d->concurrent_change && d->writes && i==0x1400 && s==1) {
  d->comm[4][2]=255;d->concurrent_change=false;
 }
 return true;
}
static bool write_obj(void *ctx,uint16_t i,uint8_t s,uint8_t n,uint32_t v) {
 Drive *d=ctx;bool m=false;int k=slot(i,&m);assert(k>=0);++d->writes;
 if(d->fail_write==d->writes)return false;
 if(m){
  assert(s<5 && n==(s?4:1));assert(d->comm[k][1]&0x80000000u);
  if(s)assert(d->map[k][0]==0);
  d->map[k][s]=v;
 } else {
  assert(s<6 && n==(s==1?4:s==2?1:2));
  if(s==1 && !(d->comm[k][1]&0x80000000u))assert(v==(d->comm[k][1]|0x80000000u));
  if(s!=1)assert(d->comm[k][1]&0x80000000u);
  d->comm[k][s]=v;
 }
 return true;
}
static void golden(Drive *d) {
 memset(d,0,sizeof(*d));
 for(unsigned k=0;k<8;++k) {
  d->comm[k][1]=0x80000700u+k;d->comm[k][2]=255;
  d->map[k][0]=2;d->map[k][1]=0xABCD0010;d->map[k][2]=0xABCE0010;
 }
 d->comm[0][1]=0x201;d->comm[0][2]=1;d->map[0][0]=4;
 d->map[0][1]=0x60C10110;d->map[0][2]=0x60C10210;
 d->map[0][3]=0x60C10310;d->map[0][4]=0x60400010;
 d->comm[4][1]=0x181;d->comm[4][2]=1;d->map[4][0]=3;
 d->map[4][1]=0x60410010;d->map[4][2]=0x603F0010;d->map[4][3]=0x60640020;
}
static bool ensure(Drive *d,bool allow,A2_PdoAudit *a) {
 A2_PdoIo io={d,read_obj,write_obj,NULL};return A2_PdoEnsure(&io,1,allow,a);
}
int main(void) {
 Drive d;A2_PdoAudit a;golden(&d);
 assert(ensure(&d,true,&a));assert(a.verified && a.writes==0 && a.mismatches==0);
 /* Mismatch in any managed field must be corrected and fully verified. */
 const struct {unsigned k,s;bool map;} fields[]={
  {0,1,0},{0,2,0},{0,0,1},{0,1,1},{0,2,1},{0,3,1},{0,4,1},
  {4,1,0},{4,2,0},{4,3,0},{4,5,0},{4,0,1},{4,1,1},{4,2,1},{4,3,1},
  {1,1,0},{2,1,0},{3,1,0},{5,1,0},{6,1,0},{7,1,0}};
 for(unsigned j=0;j<sizeof(fields)/sizeof(fields[0]);++j) {
  golden(&d);unsigned k=fields[j].k,s=fields[j].s;
  if(fields[j].map)d.map[k][s]^=1;
  else if(k!=0 && k!=4)d.comm[k][s]&=~0x80000000u;
  else d.comm[k][s]^=1;
  assert(ensure(&d,true,&a));assert(a.verified && a.mismatches && a.repaired==1);
  d.reads=0;d.writes=0;assert(ensure(&d,true,&a) && a.writes==0);
 }
 /* Coworker's entirely different maps/COB-IDs/types, extra entries, event timers. */
 golden(&d);d.comm[0][1]=0x321;d.comm[4][1]=0x281;
 d.map[0][0]=0;d.map[0][1]=0x607A0020;d.map[4][0]=4;
 d.comm[0][2]=255;d.comm[4][2]=254;d.comm[4][3]=100;d.comm[4][5]=20;
 for(unsigned k=1;k<8;++k)if(k!=4)d.comm[k][1]&=~0x80000000u;
 uint32_t dormant=d.map[2][1];assert(ensure(&d,true,&a));assert(a.repaired==8);
 assert(d.map[2][1]==dormant); /* Disable unused PDOs, preserve their dormant maps. */
 unsigned all_writes=a.writes;
 for(unsigned fail=1;fail<=all_writes;++fail) {
  golden(&d);d.comm[0][2]=255;d.comm[4][2]=255;
  d.fail_write=fail;
  /* This smaller repair may end before fail; test every write actually used. */
  bool ok=ensure(&d,true,&a);
  if(d.writes>=fail)assert(!ok && !a.verified && a.failed_index);
 }
 golden(&d);d.comm[0][2]=255;assert(ensure(&d,true,&a));unsigned used=a.writes;
 for(unsigned j=1;j<=used;++j) {
  golden(&d);d.comm[0][2]=255;d.bad_readback=j;
  assert(!ensure(&d,true,&a) && !a.verified && a.failed_index);
 }
 /* Full initial audit fails before ANY mutation when an SDO is unavailable. */
 golden(&d);assert(ensure(&d,true,&a));unsigned initial=a.reads/2;
 for(unsigned j=1;j<=initial;++j) {
  golden(&d);d.comm[0][2]=255;d.fail_read=j;
  assert(!ensure(&d,true,&a) && !a.verified && d.writes==0);
 }
 golden(&d);d.comm[0][2]=255;assert(!ensure(&d,false,&a) && !d.writes);
 golden(&d);d.comm[0][2]=255;d.concurrent_change=true;
 assert(!ensure(&d,true,&a) && !a.verified); /* Final audit catches cross-PDO change. */
 A2_PdoIo io={&d,read_obj,write_obj,NULL};
 assert(!A2_PdoEnsure(&io,0,true,&a) && !a.verified);
 assert(!A2_PdoEnsure(&io,128,true,&a) && !a.verified);
 puts("PASS PDO preflight: clean/no writes; every mismatch; coworker profile; disable old IDs before remap; 8-PDO audit; per-write readback; SDO failures; readonly; final cross-PDO recheck");
}
