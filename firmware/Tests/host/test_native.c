/* Exercise the REAL cloned CANopenNode core with a deterministic test transport.
 * This does not emulate STM32 IRQ latency, the transceiver or the servo plant. */
#include "test_can.h"
#include "CANopen.h"
#include "OD.h"
#include "asda_a2_cycle.h"
#include "asda_a2_profile.h"
#include <assert.h>
#include <limits.h>
#include <stdio.h>
#include <string.h>

static CO_t *co;
static unsigned feedback_commits,hb_changes,hb_timeouts,hb_resets,emcy_seen,foreign_seen;
static OD_extension_t feedback_extension;
static ODR_t feedback_write(OD_stream_t *s,const void *b,OD_size_t n,OD_size_t *w) {
 ODR_t ret=OD_writeOriginal(s,b,n,w);
 if(ret==ODR_OK && s->subIndex==3 && n==4)++feedback_commits;
 return ret;
}
static void hb_change(uint8_t id,uint8_t idx,CO_NMT_internalState_t state,void *p) {
 (void)state;(void)p;assert(id==1 && idx==0);++hb_changes;
}
static void hb_timeout(uint8_t id,uint8_t idx,void *p) {
 (void)p;assert(id==1 && idx==0);++hb_timeouts;
}
static void hb_reset(uint8_t id,uint8_t idx,void *p) {
 (void)p;assert(id==1 && idx==0);++hb_resets;
}
static void emcy(uint16_t id,uint16_t code,uint8_t reg,uint8_t bit,uint32_t info) {
 (void)reg;(void)bit;(void)info;
 if(id==0x81) {assert(code==0x6200);++emcy_seen;}
}
static void foreign(void *p) {(void)p;++foreign_seen;}
static void start_stack(void) {
 uint32_t used=0,err=0;
 co=CO_new(NULL,&used);assert(co && used);
 assert(CO_CANinit(co,NULL,1000)==CO_ERROR_NO);
 CO_ReturnError_t r=CO_CANopenInit(co,NULL,NULL,OD,NULL,0,500,1000,500,false,10,&err);
 if(r!=CO_ERROR_NO)fprintf(stderr,"CO_CANopenInit=%d OD=%04X\n",r,(unsigned)err);
 assert(r==CO_ERROR_NO);
 feedback_extension.read=OD_readOriginal;feedback_extension.write=feedback_write;
 assert(OD_extension_init(OD_ENTRY_H2101,&feedback_extension)==ODR_OK);
 r=CO_CANopenInitPDO(co,co->em,OD,10,&err);
 if(r!=CO_ERROR_NO)fprintf(stderr,"CO_CANopenInitPDO=%d OD=%04X\n",r,(unsigned)err);
 assert(r==CO_ERROR_NO);
 CO_CANsetNormalMode(co->CANmodule);
 CO_HBconsumer_initCallbackNmtChanged(co->HBcons,0,NULL,hb_change);
 CO_HBconsumer_initCallbackTimeout(co->HBcons,0,NULL,hb_timeout);
 CO_HBconsumer_initCallbackRemoteReset(co->HBcons,0,NULL,hb_reset);
 CO_EM_initCallbackRx(co->em,emcy);
 CO_SYNC_initCallbackPre(co->SYNC,NULL,foreign);
 assert(CO_process(co,false,1000,NULL)==CO_RESET_NOT);
 assert(CO_NMT_getInternalState(co->NMT)==CO_NMT_PRE_OPERATIONAL);
 assert(co->RPDO[0].PDO_common.valid && co->RPDO[0].PDO_common.dataLength==8);
 assert(co->TPDO[0].PDO_common.valid && co->TPDO[0].PDO_common.dataLength==8);
 for(unsigned i=1;i<4;++i)assert(!co->TPDO[i].PDO_common.valid && !co->RPDO[i].PDO_common.valid);
 CO_NMT_sendInternalCommand(co->NMT,CO_NMT_ENTER_OPERATIONAL);
 assert(CO_process(co,false,1000,NULL)==CO_RESET_NOT);
 assert(CO_NMT_getInternalState(co->NMT)==CO_NMT_OPERATIONAL);
 test_can_clear();
}
static void periodic(void) {
 test_now_us+=1000;
 bool_t sync=CO_process_SYNC(co,1000,NULL);
 CO_process_RPDO(co,sync,1000,NULL);
 CO_process_TPDO(co,sync,1000,NULL);
}
static void command(int32_t q,uint16_t cw) {
 OD_RAM.x2100_a2Command.positionLow=(uint16_t)(uint32_t)q;
 OD_RAM.x2100_a2Command.positionHigh=(uint16_t)((uint32_t)q>>16);
 OD_RAM.x2100_a2Command.difference=0;OD_RAM.x2100_a2Command.controlword=cw;
}
static int32_t frame_position(const TestFrame *f) {
 uint32_t u=(uint32_t)f->data[0]|((uint32_t)f->data[1]<<8)|
  ((uint32_t)f->data[2]<<16)|((uint32_t)f->data[3]<<24);
 int32_t q;memcpy(&q,&u,sizeof(q));return q;
}
static void native_pdo_sync(uint32_t period) {
 /* Initial OFF is a native asynchronous TPDO; no SYNC is sent before it. */
 unsigned commits_before=feedback_commits;test_can_clear();
 command(-4,0);assert(OD_set_u8(OD_ENTRY_H1800,2,254,false)==ODR_OK);
 CO_TPDOsendRequest(&co->TPDO[0]);periodic();
 assert(test_tx_count==1 && test_tx[0].frame.id==0x201 && test_tx[0].frame.length==8);
 assert(frame_position(&test_tx[0].frame)==-4);
 for(unsigned i=4;i<8;++i)assert(test_tx[0].frame.data[i]==0);
 assert(OD_set_u8(OD_ENTRY_H1800,2,1,false)==ODR_OK);
 assert(OD_set_u32(OD_ENTRY_H1006,0,period,false)==ODR_OK);
 while(test_tx_count<3)periodic();
 assert(test_tx[1].frame.id==0x80 && test_tx[1].frame.length==0);
 assert(test_tx[2].frame.id==0x201 && frame_position(&test_tx[2].frame)==-4);
 uint32_t first_sync=test_tx[1].at_us;
 /* Feedback arrives after SYNC; native synchronous RPDO must defer OD update. */
 const uint8_t feedback[8]={0x07,0x56,0,0,0xFC,0xFF,0xFF,0xFF};
 test_can_receive(co->CANmodule,0x181,feedback,8);
 CO_process_RPDO(co,false,0,NULL);assert(feedback_commits==commits_before);
 command(123456,15);
 size_t n=test_tx_count;
 while(test_tx_count==n)periodic();
 assert(test_tx[n].frame.id==0x80 && test_tx[n].at_us-first_sync==period);
 assert(test_tx[n+1].frame.id==0x201 && frame_position(&test_tx[n+1].frame)==123456);
 assert(test_tx[n+1].frame.data[6]==15 && test_tx[n+1].frame.data[7]==0);
 assert(feedback_commits==commits_before+1 && OD_RAM.x2101_a2Feedback.statusword==0x5607);
 assert(OD_RAM.x2101_a2Feedback.errorcode==0 && OD_RAM.x2101_a2Feedback.actualPosition==-4);
 /* Extra ticks never add an extra cyclic TPDO. */
 n=test_tx_count;for(unsigned i=0;i<period/1000u-1u;++i)periodic();assert(test_tx_count==n);
 periodic();assert(test_tx_count==n+2);
 /* Explicit zero period stops the native producer. */
 assert(OD_set_u32(OD_ENTRY_H1006,0,0,false)==ODR_OK);
 n=test_tx_count;for(unsigned i=0;i<30;++i)periodic();assert(test_tx_count==n);
 /* NMT master emits the targeted standard command, with no implicit local change. */
 assert(CO_NMT_sendCommand(co->NMT,CO_NMT_ENTER_PRE_OPERATIONAL,1)==CO_ERROR_NO);
 assert(test_tx[test_tx_count-1].frame.id==0 && test_tx[test_tx_count-1].frame.length==2);
 assert(test_tx[test_tx_count-1].frame.data[0]==128 && test_tx[test_tx_count-1].frame.data[1]==1);
 assert(CO_NMT_getInternalState(co->NMT)==CO_NMT_OPERATIONAL);
 printf("PASS native OD/PDO: T=%u us, 8-byte 201/181, signed LE, OFF prime, SYNC pipeline, coherent RPDO\n",(unsigned)period);
}

/* Drive-side expedited SDO server replies only in this fixture. */
static size_t server_seen;
static uint32_t server_value;
static void server_poll(void) {
 while(server_seen<test_tx_count) {
  TestFrame *tx=&test_tx[server_seen++].frame;
  if(tx->id!=0x601)continue;
  uint8_t r[8]={0};memcpy(&r[1],&tx->data[1],3);
  if(tx->data[1]==0xFF && tx->data[2]==0x7F) {
   r[0]=0x80;r[4]=0;r[5]=0;r[6]=2;r[7]=6; /* 06020000: absent object */
  } else if(tx->data[0]==0x40) {
   r[0]=0x43;for(unsigned i=0;i<4;++i)r[i+4]=(uint8_t)(server_value>>(8*i));
  } else {
   r[0]=0x60;unsigned width=4u-((tx->data[0]>>2)&3u);server_value=0;
   for(unsigned i=0;i<width;++i)server_value|=(uint32_t)tx->data[i+4]<<(8*i);
  }
  test_can_receive(co->CANmodule,0x581,r,8);
 }
}
static void native_sdo(void) {
 CO_SDOclient_t *s=co->SDOclient;CO_SDO_abortCode_t abort=0;CO_SDO_return_t r;
 assert(CO_SDOclient_setup(s,0x601,0x581,1)==CO_SDO_RT_ok_communicationEnd);
 server_seen=test_tx_count;
 const uint8_t bytes[4]={0x78,0x56,0x34,0x12};
 for(unsigned width=1;width<=4;width*=2) {
  assert(CO_SDOclientDownloadInitiate(s,0x1006,0,width,500,false)==CO_SDO_RT_ok_communicationEnd);
  assert(CO_SDOclientDownloadBufWrite(s,bytes,width)==width);
  unsigned i=0;
  do {r=CO_SDOclientDownload(s,1000,false,false,&abort,NULL,NULL);server_poll();assert(++i<10);}while(r>0);
  assert(r==0 && abort==0);
  uint32_t expected=0;for(unsigned j=0;j<width;++j)expected|=(uint32_t)bytes[j]<<(8*j);
  assert(server_value==expected);CO_SDOclientClose(s);
 }
 size_t length=0;
 assert(CO_SDOclientUploadInitiate(s,0x1006,0,500,false)==0);
 do {r=CO_SDOclientUpload(s,1000,false,&abort,NULL,&length,NULL);server_poll();}while(r>0);
 uint8_t read[4]={0};assert(r==0 && length==4 && CO_SDOclientUploadBufRead(s,read,4)==4);
 assert(memcmp(read,bytes,4)==0);CO_SDOclientClose(s);
 assert(CO_SDOclientUploadInitiate(s,0x7FFF,0,500,false)==0);
 do {r=CO_SDOclientUpload(s,1000,false,&abort,NULL,&length,NULL);server_poll();}while(r>0);
 assert(r<0 && abort==CO_SDO_AB_NOT_EXIST);CO_SDOclientClose(s);
 puts("PASS native SDO client: widths 1/2/4, upload, drive abort propagated");
}
static void native_supervision(void) {
 uint8_t state=5;test_can_receive(co->CANmodule,0x701,&state,1);
 (void)CO_process(co,false,1000,NULL);assert(hb_changes==1);
 for(unsigned i=0;i<499;++i)(void)CO_process(co,false,1000,NULL);
 assert(hb_timeouts==0);
 (void)CO_process(co,false,1000,NULL);assert(hb_timeouts==1);
 test_can_receive(co->CANmodule,0x701,&state,1);(void)CO_process(co,false,1000,NULL);
 state=0;test_can_receive(co->CANmodule,0x701,&state,1);(void)CO_process(co,false,1000,NULL);
 assert(hb_resets==1);
 const uint8_t alarm[8]={0,0x62,0x20,0,0x01,0x03,0,0};
 test_can_receive(co->CANmodule,0x81,alarm,8);
 (void)CO_process(co,false,1000,NULL);assert(emcy_seen==1);
 test_can_receive(co->CANmodule,0x80,NULL,0);assert(foreign_seen==1);
 puts("PASS native supervision: heartbeat timeout/reboot, EMCY and foreign SYNC callbacks");
}
static A2_Cycle fresh(void) {
 A2_Cycle c;assert(A2_CycleInit(&c,10000,40));assert(A2_CycleStart(&c,0,-4));return c;
}
static void ready(A2_Cycle *c) {
 *c=fresh();A2_CycleFeedback(c,0,0x4201,0,-4);
 assert(!A2_CycleEnableHold(c,3000000));
 for(uint32_t t=1000;t<=3000000;t+=1000) {
  A2_CycleTick(c,t);if(t%10000==0)A2_CycleFeedback(c,t,0x4201,0,-4);
 }
 assert(A2_CycleLockReady(c,3000000));assert(A2_CycleEnableHold(c,3000000));
 A2_CycleFeedback(c,3000000,0x5607,0,-4);assert(c->active_seen && c->fault==0);
}
static void motion_and_faults(void) {
 A2_Cycle c;ready(&c);
 A2_Waypoint p[3]={{-4,0},{96,0},{-4,0}};
 assert(A2_CycleStartTrajectory(&c,p,3));
 A2_CycleOnSync(&c);assert(c.target==-4 && c.trajectory_index==1);
 A2_CycleTick(&c,3001000);assert(c.trajectory_index==1);
 A2_CycleOnSync(&c);assert(c.target==96 && c.trajectory_index==2);
 A2_CycleOnSync(&c);assert(c.target==-4 && c.final_point_pending && c.trajectory_active);
 A2_CycleOnSync(&c);assert(c.final_ack_wait && c.trajectory_active);
 A2_CycleTick(&c,3002000);assert(c.trajectory_active);
 c.sync_confirmed=c.final_sync_goal;A2_CycleTick(&c,3003000);assert(!c.trajectory_active && c.fault==0);
 ready(&c);A2_CycleFeedback(&c,3000000,0x5607,0,99996);assert(c.fault==0);
 A2_CycleFeedback(&c,3000000,0x5607,0,99997);assert(c.fault==A2_FAULT_DRIFT && c.wanted_cw==0);
 assert(c.fault_target==-4 && c.fault_actual==99997);assert(!A2_CycleEnableHold(&c,0));
 assert(!A2_CycleStart(&c,0,0));
 ready(&c);A2_CycleTick(&c,3001041);assert(c.fault&A2_FAULT_TICK);
 c=fresh();for(uint32_t t=1000;t<=100000;t+=1000)A2_CycleTick(&c,t);
 assert(c.fault==A2_FAULT_RX_TIMEOUT);
 ready(&c);A2_CycleFeedback(&c,3000000,0x0607,0,-4);assert(c.fault&A2_FAULT_SYNC_LOST);
 ready(&c);A2_CycleFeedback(&c,3000000,0x4201,0,-4);assert(c.fault&A2_FAULT_STATE);
 ready(&c);A2_CycleFeedback(&c,3000000,0x068F,0x6200,-4);assert(c.fault&A2_FAULT_DRIVE);
 c=fresh();A2_CycleFeedback(&c,0,0x5607,0,-4);assert(c.fault&A2_FAULT_STATE);
 ready(&c);A2_CycleFault(&c,A2_FAULT_REQUEST);assert(c.wanted_cw==0 && !c.trajectory_active);
 /* Modular microsecond timestamp arithmetic survives rollover. */
 c=fresh();c.start_us=UINT32_MAX-5000;c.last_tick_us=UINT32_MAX-500;c.tick_seen=true;
 A2_CycleTick(&c,499);assert(c.fault==0 && c.max_tick_error_us==0);
 assert(!A2_CycleInit(&c,10500,40));assert(A2_CycleInit(&c,1000,40));assert(!A2_CycleInit(&c,500,40));
 puts("PASS motion supervisor: warmup/enable, one point/SYNC, final wire ACK, fault latching/stop/wrap");
}
static void sine_profile(void) {
 static A2_Waypoint p[3001];int32_t amplitude=0;
 assert(A2_SineAmplitude(32000000,30000,&amplitude) && amplitude==2666667);
 assert(A2_BuildSine(p,3001,-4,amplitude,3));
 assert(p[0].position==-4 && p[3000].position==-4);
 int32_t min=INT32_MAX,max=INT32_MIN;unsigned zero_crossings=0;
 for(unsigned i=0;i<3001;++i) {
  assert(p[i].difference==0);
  assert(p[i].position>=-4-amplitude && p[i].position<=-4+amplitude);
  if(p[i].position<min)min=p[i].position;
  if(p[i].position>max)max=p[i].position;
  if(i && p[i-1].position<-4 && p[i].position>=-4)++zero_crossings;
 }
 assert(min==-4-amplitude && max==-4+amplitude && zero_crossings==3);
 assert(!A2_BuildSine(p,3001,INT32_MAX,amplitude,3));
 assert(!A2_BuildSine(p,3000,0,amplitude,3));
 assert(!A2_SineAmplitude(-1,30000,&amplitude));
 puts("PASS preserved sine: 32M PUU/rev, +/-30 degrees, three cycles, 3001 points, zero difference");
}
static void native_advisory_confinement(void) {
 start_stack();co->NMT->NMTcontrol=CO_NMT_ERR_ON_ERR_REG|CO_ERR_REG_GENERIC_ERR|CO_ERR_REG_COMMUNICATION;
 const uint16_t status[]={CO_CAN_ERRTX_WARNING,CO_CAN_ERRRX_WARNING,CO_CAN_ERR_WARN_PASSIVE,0};
 for(unsigned i=0;i<4;++i) {
  co->CANmodule->CANerrorStatus=status[i];assert(CO_process(co,false,1000,NULL)==CO_RESET_NOT);
  assert(CO_NMT_getInternalState(co->NMT)==CO_NMT_OPERATIONAL);
 }
 puts("PASS native NMT policy: warning/passive reports do not leave operational state");
 CO_delete(co);
}
int main(void) {
 setvbuf(stdout,NULL,_IONBF,0);
 motion_and_faults();sine_profile();start_stack();native_pdo_sync(10000);native_pdo_sync(1000);native_sdo();native_supervision();
 CO_delete(co);native_advisory_confinement();puts("ALL HOST TESTS PASSED");return 0;
}
