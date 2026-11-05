#include "asda_a2_pdo.h"
#include <stddef.h>
#include <string.h>

#define PDO_DISABLED 0x80000000u
typedef struct {
    uint16_t comm,map;
    uint32_t cob,mapping[4];
    uint8_t count;
    bool active,tx;
} PdoSpec;

static bool rd(const A2_PdoIo *io,A2_PdoAudit *a,uint16_t i,uint8_t s,uint8_t n,uint32_t *v) {
    ++a->reads;
    if(io->read(io->context,i,s,n,v))return true;
    a->failed_index=i;a->failed_sub=s;return false;
}
static bool wr(const A2_PdoIo *io,A2_PdoAudit *a,uint16_t i,uint8_t s,uint8_t n,uint32_t v) {
    ++a->writes;
    if(!io->write(io->context,i,s,n,v)) {a->failed_index=i;a->failed_sub=s;return false;}
    uint32_t actual=0;
    if(!rd(io,a,i,s,n,&actual))return false;
    if(actual==v)return true;
    a->failed_index=i;a->failed_sub=s;return false;
}
static bool check(const A2_PdoIo *io,A2_PdoAudit *a,uint16_t i,uint8_t s,
                  uint8_t n,uint32_t expected,bool *dirty) {
    uint32_t actual=0;
    if(!rd(io,a,i,s,n,&actual))return false;
    if(actual!=expected) {
        *dirty=true;++a->mismatches;
        if(io->mismatch)io->mismatch(io->context,i,s,expected,actual);
    }
    return true;
}
static bool audit(const A2_PdoIo *io,A2_PdoAudit *a,const PdoSpec *p,bool *dirty,uint32_t *old) {
    *dirty=false;
    if(!rd(io,a,p->comm,1,4,old))return false;
    uint32_t expected=p->active?p->cob:(*old|PDO_DISABLED);
    if(*old!=expected) {
        *dirty=true;++a->mismatches;
        if(io->mismatch)io->mismatch(io->context,p->comm,1,expected,*old);
    }
    if(!p->active)return true; /* Preserve dormant mapping and COB-ID bits. */
    if(!check(io,a,p->comm,2,1,1,dirty) ||
       !check(io,a,p->map,0,1,p->count,dirty))return false;
    for(uint8_t j=0;j<p->count;++j)
        if(!check(io,a,p->map,j+1u,4,p->mapping[j],dirty))return false;
    if(p->tx && (!check(io,a,p->comm,3,2,0,dirty) ||
                 !check(io,a,p->comm,5,2,0,dirty)))return false;
    return true;
}
static bool repair(const A2_PdoIo *io,A2_PdoAudit *a,const PdoSpec *p,uint32_t old) {
    /* Disable using the ACTUAL old COB-ID before changing its identifier. */
    if(!wr(io,a,p->comm,1,4,old|PDO_DISABLED))return false;
    if(!p->active)return true;
    if(!wr(io,a,p->map,0,1,0))return false;
    for(uint8_t j=0;j<p->count;++j)
        if(!wr(io,a,p->map,j+1u,4,p->mapping[j]))return false;
    if(!wr(io,a,p->comm,2,1,1))return false;
    if(p->tx && (!wr(io,a,p->comm,3,2,0) || !wr(io,a,p->comm,5,2,0)))return false;
    if(!wr(io,a,p->map,0,1,p->count))return false;
    return wr(io,a,p->comm,1,4,p->cob);
}
bool A2_PdoEnsure(const A2_PdoIo *io,uint8_t node,bool allow_repair,A2_PdoAudit *a) {
    if(!a)return false;
    memset(a,0,sizeof(*a));
    if(!io || !io->read || !io->write || node==0u || node>127u)return false;
    PdoSpec p[8]={0};bool dirty[8]={0};uint32_t old[8]={0};
    for(unsigned j=0;j<4u;++j) {
        p[j].comm=(uint16_t)(0x1400u+j);p[j].map=(uint16_t)(0x1600u+j);
        p[j+4].comm=(uint16_t)(0x1800u+j);p[j+4].map=(uint16_t)(0x1A00u+j);p[j+4].tx=true;
    }
    p[0].active=true;p[0].cob=0x200u+node;p[0].count=4;
    const uint32_t command[]={0x60C10110u,0x60C10210u,0x60C10310u,0x60400010u};
    memcpy(p[0].mapping,command,sizeof(command));
    p[4].active=true;p[4].cob=0x180u+node;p[4].count=3;
    const uint32_t feedback[]={0x60410010u,0x603F0010u,0x60640020u};
    memcpy(p[4].mapping,feedback,sizeof(feedback));
    /* All necessary objects must be readable before the first configuration write. */
    for(unsigned j=0;j<8u;++j)if(!audit(io,a,&p[j],&dirty[j],&old[j]))return false;
    if(a->mismatches && !allow_repair)return false;
    for(unsigned j=0;j<8u;++j)if(dirty[j]) {
        if(!repair(io,a,&p[j],old[j]))return false;
        ++a->repaired;
    }
    /* Recheck BOTH active PDOs and all six unused disabled PDOs, independently
     * of per-write acknowledgements. Failure must prevent NMT start/enable. */
    for(unsigned j=0;j<8u;++j) {
        bool changed=false;uint32_t current=0;
        if(!audit(io,a,&p[j],&changed,&current))return false;
        if(changed) {a->failed_index=p[j].comm;a->failed_sub=1;return false;}
    }
    a->verified=true;return true;
}
