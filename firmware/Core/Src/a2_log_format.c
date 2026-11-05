#include "a2_log_format.h"
#include <string.h>
void A2_RingInit(A2_LogRing *r,A2_LogRecord *p,uint32_t n) {
 r->data=p;r->capacity=n;
 atomic_store_explicit(&r->head,0,memory_order_relaxed);
 atomic_store_explicit(&r->tail,0,memory_order_relaxed);
}
bool A2_RingPush(A2_LogRing *r,const A2_LogRecord *v) {
 uint32_t h=atomic_load_explicit(&r->head,memory_order_relaxed);
 uint32_t t=atomic_load_explicit(&r->tail,memory_order_acquire);
 if(!r->capacity || h-t>=r->capacity)return false;
 r->data[h%r->capacity]=*v;
 atomic_store_explicit(&r->head,h+1u,memory_order_release);return true;
}
uint32_t A2_RingAvailable(const A2_LogRing *r) {
 return atomic_load_explicit(&r->head,memory_order_acquire)-atomic_load_explicit(&r->tail,memory_order_relaxed);
}
uint32_t A2_RingPeek(const A2_LogRing *r,A2_LogRecord *p,uint32_t max) {
 uint32_t t=atomic_load_explicit(&r->tail,memory_order_relaxed),n=A2_RingAvailable(r);
 if(n>max)n=max;
 for(uint32_t j=0;j<n;++j)p[j]=r->data[(t+j)%r->capacity];
 return n;
}
void A2_RingConsume(A2_LogRing *r,uint32_t n) {
 atomic_fetch_add_explicit(&r->tail,n,memory_order_release);
}
uint32_t A2_ArchivePeek(const A2_LogRing *r,uint32_t offset,A2_LogRecord *p,uint32_t max) {
 uint32_t end=atomic_load_explicit(&r->head,memory_order_acquire);
 if(!r->capacity || offset>=end || end>r->capacity)return 0;
 uint32_t n=end-offset;if(n>max)n=max;
 for(uint32_t j=0;j<n;++j)p[j]=r->data[offset+j];
 return n;
}
uint32_t A2_LogCrc32(uint32_t previous,const void *data,size_t n) {
 const uint8_t *p=data;uint32_t c=~previous;
 while(n--) {
  c^=*p++;
  for(unsigned i=0;i<8;++i)c=(c>>1)^((0u-(c&1u))&0xEDB88320u);
 }
 return ~c;
}
