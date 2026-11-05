#!/usr/bin/env python3
"""Actual native SYNC timing helpers + TX event reader with mock FDCAN.

This is a software policy/sequence regression, not a physical bus simulation.
"""
from pathlib import Path
import os, subprocess, tempfile
ROOT=Path(__file__).resolve().parents[1]
def extract(source,name):
 a=source.index('static '+('void ')+name+'(');b=source.index('{',a)+1;depth=1
 while depth:depth+=(source[b]=='{')-(source[b]=='}');b+=1
 return source[a:b]+'\n'
fixture=r'''
#include "asda_a2_task.h"
#include <stdbool.h>
#include <stdio.h>
#include <assert.h>
#include <string.h>
#define HAL_OK 0
#define FDCAN_FLAG_TX_EVT_FIFO_ELT_LOST 1u
#define FDCAN_TXEFS_EFFL 0x3fu
#define A2_PDO_ID 0x201u
#define A2_SYNC_ID 0x80u
#define __HAL_FDCAN_CLEAR_FLAG(h,flag) ((h)->Instance->IR&=~(flag))
typedef struct {uint32_t Identifier,TxTimestamp;} FDCAN_TxEventFifoTypeDef;
static struct {uint32_t IR,TXEFS;} regs;
static struct {__typeof__(regs) *Instance;} hfdcan2={&regs};
typedef struct {bool isProducer;uint32_t timer;} CO_SYNC_t;
static CO_SYNC_t sync;
static struct {CO_SYNC_t *SYNC;} stack={&sync};
static struct {__typeof__(stack) *canOpenStack;} node={&stack};
static struct {uint32_t x1006_communicationCyclePeriod;} OD_PERSIST_COMM;
static A2_Cycle cycle;
static uint16_t capture;
static ASDA_A2_SyncTiming sync_timing;
static uint16_t sync_request_stamps[32],sync_before_stamp,last_sync_stamp,expected_cw[32];
static bool sync_before_armed,have_sync_stamp;
static uint32_t tx_event_count,sync_min_us,sync_max_us,sync_max_error_us,tx_cause,tx_detail;
static FDCAN_TxEventFifoTypeDef queue[64];static unsigned qget,qput;static bool fail_read;
static uint16_t HAL_FDCAN_GetTimestampCounter(const __typeof__(hfdcan2) *h) {(void)h;return capture;}
static int HAL_FDCAN_GetTxEvent(__typeof__(hfdcan2) *h,FDCAN_TxEventFifoTypeDef *e) {
 if(fail_read)return -1;
 assert(qget<qput);*e=queue[qget++];h->Instance->TXEFS=qput-qget;return HAL_OK;
}
static void native_tx_fault(uint32_t source,uint32_t detail) {
 if(!cycle.fault){tx_cause=source;tx_detail=detail;}A2_CycleFault(&cycle,A2_FAULT_TX);
}
static uint32_t absolute_delta(uint32_t a,uint32_t b) {return a>b?a-b:b-a;}
static void reset(void) {
 assert(A2_CycleInit(&cycle,A2_CYCLE_US,40));assert(A2_CycleStart(&cycle,0,0));
 memset(&sync_timing,0,sizeof(sync_timing));memset(&regs,0,sizeof(regs));
 memset(sync_request_stamps,0,sizeof(sync_request_stamps));
 have_sync_stamp=false;sync_before_armed=false;sync_min_us=UINT32_MAX;sync_max_us=sync_max_error_us=0;
 tx_cause=tx_detail=tx_event_count=0;qget=qput=0;fail_read=false;
 sync.isProducer=true;sync.timer=A2_CYCLE_US-1000u;OD_PERSIST_COMM.x1006_communicationCyclePeriod=A2_CYCLE_US;
}
static void event(uint32_t id,uint16_t stamp) {
 assert(qput<64u);queue[qput++]=(FDCAN_TxEventFifoTypeDef){id,stamp};regs.TXEFS=qput-qget;
}
'''
main=r'''
static void successful(uint16_t request,uint16_t sent) {
 capture=request;sync_timing_prepare();assert(sync_before_armed);
 sync_timing_requested();A2_CycleOnSync(&cycle);
 event(A2_SYNC_ID,sent);read_tx_events();qget=qput=0;
}
int main(void) {
 reset();successful(1000,1000);successful(1000+A2_CYCLE_US,1202+A2_CYCLE_US);
 assert(cycle.fault==0 && sync_timing.interval_warnings==1 && sync_timing.max_start_delay_us==202);
 assert(sync_max_us==A2_CYCLE_US+202 && sync_max_error_us==202);
 successful(1000+2u*A2_CYCLE_US,1000+2u*A2_CYCLE_US);
 assert(cycle.fault==0 && sync_timing.interval_warnings==2 && sync_timing.samples==3);
 assert(cycle.sync_confirmed==3 && cycle.sync_requests==3);
 reset();successful(1000,1000+A2_SYNC_START_LIMIT_US);assert(cycle.fault==0);
 successful(1000+A2_CYCLE_US,1001+A2_CYCLE_US+A2_SYNC_START_LIMIT_US);
 assert(cycle.fault==A2_FAULT_WIRE_TIME && sync_timing.fault_valid && sync_timing.fault_request==2);
 assert(sync_timing.fault_start_delay_us==A2_SYNC_START_LIMIT_US+1u);
 assert(sync_timing.fault_interval_us==A2_CYCLE_US+1u); /* Interval normal can hide fixed lateness. */
 ASDA_A2_SyncTiming first=sync_timing;
 successful(1000+2*A2_CYCLE_US,1000+2*A2_CYCLE_US+600);
 assert(sync_timing.fault_start_delay_us==first.fault_start_delay_us && sync_timing.fault_request==first.fault_request);
 reset();successful(65500,(uint16_t)(65500+202));successful((uint16_t)(65500+A2_CYCLE_US),(uint16_t)(65500+A2_CYCLE_US));
 assert(cycle.fault==0 && sync_timing.max_start_delay_us==202); /* 16-bit timestamp wrap. */
 reset();cycle.sync_requests=cycle.sync_confirmed=UINT32_MAX;
 successful(65500,(uint16_t)(65500+A2_SYNC_START_LIMIT_US+1));
 assert(cycle.sync_confirmed==0 && cycle.sync_requests==0 && sync_timing.fault_valid && sync_timing.fault_request==0);
 reset();successful(1000,999);assert(cycle.fault==A2_FAULT_WIRE_TIME); /* Old/unmatched phase cannot wrap into acceptance. */
 reset();event(A2_SYNC_ID,1000);read_tx_events();assert(tx_cause==A2_TX_SYNC_ACK_SEQUENCE && cycle.sync_confirmed==0);
 reset();cycle.sync_requests=33;event(A2_SYNC_ID,1000);read_tx_events();assert(tx_cause==A2_TX_SYNC_ACK_SEQUENCE);
 reset();sync_timing_requested();assert(tx_cause==A2_TX_SYNC_LEDGER && cycle.fault==A2_FAULT_TX);
 reset();cycle.sync_requests=32;capture=1000;sync_timing_prepare();sync_timing_requested();assert(tx_cause==A2_TX_SYNC_LEDGER);
 reset();OD_PERSIST_COMM.x1006_communicationCyclePeriod=0;sync_timing_prepare();assert(!sync_before_armed);
 reset();sync.isProducer=false;sync_timing_prepare();assert(!sync_before_armed);
 reset();sync.timer=A2_CYCLE_US-1001u;sync_timing_prepare();assert(!sync_before_armed);
 reset();regs.IR=FDCAN_FLAG_TX_EVT_FIFO_ELT_LOST;read_tx_events();assert(cycle.fault==A2_FAULT_FIFO);
 reset();event(A2_SYNC_ID,0);fail_read=true;read_tx_events();assert(cycle.fault==A2_FAULT_FIFO);
 reset();cycle.running=false;event(A2_SYNC_ID,1000);read_tx_events();assert(cycle.fault==0 && sync_timing.samples==0);
 reset();cycle.pdo_requests=1;expected_cw[0]=15;event(A2_PDO_ID,1000);read_tx_events();assert(cycle.confirmed_cw==15 && cycle.pdo_confirmed==1);
 reset();cycle.pdo_requests=1;cycle.pdo_confirmed=1;
 unsigned warnings=0;uint32_t last_delay=0;uint16_t origin=65000;
 for(uint32_t i=0;i<300001u;++i) {
  uint32_t delay=(i%997u==0)?202u:(i%503u==0?400u:0u);
  if(i && absolute_delta(delay,last_delay)>A2_SYNC_BUDGET_US)++warnings;
  uint16_t request=(uint16_t)(origin+i*A2_CYCLE_US);
  successful(request,(uint16_t)(request+delay));
  assert(cycle.fault==0 && cycle.sync_requests==cycle.sync_confirmed);
  last_delay=delay;
 }
 assert(sync_timing.interval_warnings==warnings && sync_timing.samples==300001u);
 printf("PASS SYNC slot %u us: 1202-us case becomes telemetry; half-slot start bound, hidden fixed lateness, first snapshot, wraps, ledger/FIFO failures, 300001 confirmations\n",A2_CYCLE_US);
}
'''
def main_fn():
 source=(ROOT/'Core/Src/asda_a2_task.c').read_text()
 # Existing slot ACK/fence checks still precede the new timing capture.
 before=source[source.index('void ASDA_A2_TIM7_1ms('):source.index('void CO_app_STM32_rtBefore(')]
 assert before.index('A2_TX_SYNC_ACK_TIMEOUT')<before.index('sync_timing_prepare();')
 assert before.index('A2_TX_PDO_DEADLINE')<before.index('sync_timing_prepare();')
 after=source[source.index('void CO_app_STM32_rtAfterRPDO('):source.index('static void foreign_sync(')]
 assert after.index('sync_timing_requested();')<after.index('A2_CycleOnSync(&cycle);')
 port=(ROOT/'CANopenNode_STM32/CO_app_STM32.c').read_text().split('canopen_app_interrupt(void)')[1]
 assert port.index('CO_app_STM32_rtBefore(')<port.index('CO_process_SYNC(')<port.index('CO_app_STM32_rtAfterRPDO(')
 functions=''.join(extract(source,n) for n in ['sync_timing_prepare','sync_timing_requested','sync_timing_event','read_tx_events'])
 with tempfile.TemporaryDirectory(prefix='a2-sync-slot-') as temp:
  c=Path(temp)/'test.c';c.write_text(fixture+functions+main)
  for period in (1000,10000):
   binary=Path(temp)/f'test{period}'
   subprocess.run([os.environ.get('CC','gcc'),'-std=gnu11','-Wall','-Wextra','-Werror','-fsanitize=address,undefined',f'-DA2_CYCLE_US={period}u','-I'+str(ROOT/'Core/Inc'),str(c),str(ROOT/'Core/Src/asda_a2_cycle.c'),'-o',str(binary)],check=True)
   env=os.environ.copy();env['ASAN_OPTIONS']='detect_leaks=0';subprocess.run([str(binary)],check=True,env=env)
if __name__=='__main__':main_fn()
