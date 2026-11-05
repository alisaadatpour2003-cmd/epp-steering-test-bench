/* Test transport only. Production builds use the repository STM32 HAL driver. */
#include "test_can.h"
#include <assert.h>
#include <string.h>
TestTx test_tx[16384];
size_t test_tx_count;
uint32_t test_now_us;
void test_can_clear(void) {test_tx_count=0;}
void test_can_receive(CO_CANmodule_t *m,uint16_t id,const uint8_t *data,uint8_t n) {
 TestFrame f={.id=id,.length=n};assert(n<=8);
 if(n)memcpy(f.data,data,n);
 for(uint16_t i=0;i<m->rxSize;++i) {
  CO_CANrx_t *rx=&m->rxArray[i];
  if(rx->CANrx_callback && ((id^rx->ident)&rx->mask)==0) {
   rx->CANrx_callback(rx->object,&f);break;
  }
 }
}
void CO_CANsetConfigurationMode(void *p) {(void)p;}
void CO_CANsetNormalMode(CO_CANmodule_t *m) {m->CANnormal=true;}
void CO_CANmodule_disable(CO_CANmodule_t *m) {if(m)m->CANnormal=false;}
CO_ReturnError_t CO_CANmodule_init(CO_CANmodule_t *m,void *p,CO_CANrx_t *rx,uint16_t nr,
 CO_CANtx_t *tx,uint16_t nt,uint16_t bitrate) {
 (void)bitrate;if(!m || !rx || !tx)return CO_ERROR_ILLEGAL_ARGUMENT;
 memset(m,0,sizeof(*m));memset(rx,0,nr*sizeof(*rx));memset(tx,0,nt*sizeof(*tx));
 m->CANptr=p;m->rxArray=rx;m->rxSize=nr;m->txArray=tx;m->txSize=nt;
 m->firstCANtxMessage=true;return CO_ERROR_NO;
}
CO_ReturnError_t CO_CANrxBufferInit(CO_CANmodule_t *m,uint16_t i,uint16_t id,uint16_t mask,
 bool_t rtr,void *object,void (*callback)(void*,void*)) {
 if(!m || i>=m->rxSize || !object || !callback)return CO_ERROR_ILLEGAL_ARGUMENT;
 m->rxArray[i]=(CO_CANrx_t){.ident=(uint16_t)(id|(rtr?0x800u:0u)),
 .mask=(uint16_t)(mask|0x800u),.object=object,.CANrx_callback=callback};return CO_ERROR_NO;
}
CO_CANtx_t *CO_CANtxBufferInit(CO_CANmodule_t *m,uint16_t i,uint16_t id,bool_t rtr,
 uint8_t n,bool_t sync) {
 if(!m || i>=m->txSize || n>8)return NULL;
 CO_CANtx_t *tx=&m->txArray[i];memset(tx,0,sizeof(*tx));
 tx->ident=id|(rtr?0x800u:0u);tx->DLC=n;tx->syncFlag=sync;return tx;
}
CO_ReturnError_t CO_CANsend(CO_CANmodule_t *m,CO_CANtx_t *tx) {
 assert(m && tx && test_tx_count<16384);
 TestTx *out=&test_tx[test_tx_count++];
 out->frame.id=(uint16_t)tx->ident;out->frame.length=tx->DLC;
 memcpy(out->frame.data,tx->data,tx->DLC);out->at_us=test_now_us;
 m->firstCANtxMessage=false;tx->bufferFull=false;return CO_ERROR_NO;
}
void CO_CANclearPendingSyncPDOs(CO_CANmodule_t *m) {(void)m;}
void CO_CANmodule_process(CO_CANmodule_t *m) {(void)m;}
