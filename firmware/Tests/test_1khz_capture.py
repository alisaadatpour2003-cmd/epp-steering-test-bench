#!/usr/bin/env python3
"""Actual RPDO hook + capture + lock-free ring over 300001 logical ticks.
Hardware CAN arrival, SDRAM timing and IRQ preemption still need board tests.
"""
from pathlib import Path
import tempfile,subprocess,os
ROOT=Path(__file__).resolve().parents[1]
def extract(s,signature):
 a=s.index(signature);b=s.index('{',a)+1;d=1
 while d:d+=(s[b]=='{')-(s[b]=='}');b+=1
 return s[a:b]+'\n'
fixture=r'''
#include "asda_a2_task.h"
#include "a2_log_format.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
#define A2_LOG_ENABLED 1
#define LOG_ACTIVE 3u
#define CO_NMT_OPERATIONAL 5
#define bool_t bool
static A2_Cycle cycle;
static bool irq_ready=true,foreign_sync_pending,sync_before_armed;
static uint32_t native_rx_updates,native_rx_seen,mono_us,native_last_sync_request_us;
static uint16_t sync_request_stamps[32],sync_before_stamp,expected_cw[32];
static struct {
 struct {uint16_t positionLow,positionHigh;int16_t difference;uint16_t controlword;} x2100_a2Command;
 struct {uint16_t statusword,errorcode;int32_t actualPosition;} x2101_a2Feedback;
} OD_RAM;
static struct {unsigned NMT;struct {unsigned transmissionType;} TPDO[1];} stack;
static struct {__typeof__(stack) *canOpenStack;} node={&stack};
static int CO_NMT_getInternalState(unsigned nmt) {(void)nmt;return CO_NMT_OPERATIONAL;}
static struct {uint32_t observed;} link_recovery;
static _Atomic unsigned state;
static _Atomic uint32_t archive_dropped,live_dropped;
static A2_LogRing archive,live;
static A2_LogRecord rows[512],live_rows[8];
static uint32_t last_feedback,first_us,last_us,capture_sequence;
static bool capture_started;
static _Atomic bool media_online;
static void native_tx_fault(uint32_t source,uint32_t detail) {(void)source;(void)detail;A2_CycleFault(&cycle,A2_FAULT_TX);}
'''
test=r'''
int main(void) {
 assert(A2_CycleInit(&cycle,1000,40));assert(A2_CycleStart(&cycle,0,0));
 cycle.ever_enabled=true;cycle.wanted_cw=15;cycle.confirmed_cw=15;
 stack.TPDO[0].transmissionType=1;
 atomic_store(&state,LOG_ACTIVE);A2_RingInit(&archive,rows,512);A2_RingInit(&live,live_rows,8);
 for(unsigned i=0;i<300001u;++i) {
  mono_us=10000u+i*1000u;A2_CycleTick(&cycle,mono_us);
  bool fresh=i%1000u!=10u && i%1000u!=11u;
  if(fresh) {
   ++native_rx_updates;OD_RAM.x2101_a2Feedback.statusword=0x5607;
   OD_RAM.x2101_a2Feedback.errorcode=0;OD_RAM.x2101_a2Feedback.actualPosition=(int32_t)(i%10u);
  }
  uint32_t count=capture_sequence;CO_app_STM32_rtAfterRPDO(1000,false);assert(capture_sequence==count);
  sync_before_armed=true;sync_before_stamp=(uint16_t)mono_us;
  CO_app_STM32_rtAfterRPDO(1000,true);
  assert(cycle.fault==0 && capture_sequence==i+1u && cycle.pdo_requests==i+1u && cycle.sync_requests==i+1u);
  A2_LogRecord r;assert(A2_RingPeek(&archive,&r,1)==1);A2_RingConsume(&archive,1);
  assert(r.sequence==i && r.time_us==i*1000u && r.feedback_sequence==native_rx_updates);
  assert(((r.flags&A2_LOG_NEW_FEEDBACK)!=0)==fresh);
  assert(r.flags&A2_LOG_NEXT_SYNC_COMMAND);assert(r.sw==0x5607 && r.error==0 && r.cw==15);
  assert(r.actual==OD_RAM.x2101_a2Feedback.actualPosition);
  cycle.sync_confirmed=cycle.sync_requests;cycle.pdo_confirmed=cycle.pdo_requests;
 }
 assert(atomic_load(&archive_dropped)==0 && atomic_load(&live_dropped)>0);
 A2_LogRecord dummy={0};while(A2_RingPush(&archive,&dummy)){}
 sync_before_armed=true;CO_app_STM32_rtAfterRPDO(1000,true);
 assert(cycle.fault==0 && cycle.wanted_cw==15 && OD_RAM.x2100_a2Command.controlword==15);
 assert(atomic_load(&archive_dropped)>0);
 puts("PASS 1 kHz capture: actual RPDO hook/capture/ring, 300001 timestamped records, missing-feedback flags, UDP overflow isolation, archive overflow counted without stopping control");
}
'''
s=(ROOT/'Core/Src/asda_a2_task.c').read_text();logger=(ROOT/'Core/Src/a2_logger.c').read_text()
functions=extract(s,'static void sync_timing_requested(')+extract(s,'static void native_command(void) {')+extract(s,'static bool native_schedule(')+extract(logger,'bool A2_LoggerCapture(')+extract(s,'void CO_app_STM32_rtAfterRPDO(')
cap=extract(logger,'bool A2_LoggerCapture(')
for forbidden in ['f_write(','f_sync(','sendto(','send(','osDelay(','printf(']:assert forbidden not in cap
with tempfile.TemporaryDirectory(prefix='a2-1khz-capture-') as tmp:
 c=Path(tmp)/'test.c';exe=Path(tmp)/'test';c.write_text(fixture+functions+test)
 subprocess.run([os.environ.get('CC','gcc'),'-std=gnu11','-O1','-Wall','-Wextra','-Werror','-fsanitize=address,undefined','-I'+str(ROOT/'Core/Inc'),str(c),str(ROOT/'Core/Src/asda_a2_cycle.c'),str(ROOT/'Core/Src/a2_log_format.c'),'-o',str(exe)],check=True)
 env=os.environ.copy();env['ASAN_OPTIONS']='detect_leaks=0';subprocess.run([str(exe)],check=True,env=env)
