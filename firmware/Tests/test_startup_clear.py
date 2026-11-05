#!/usr/bin/env python3
"""Exercise the actual boot-only recovery C body against a stateful SDO drive.
Checks fault reporting before reset, OFF/readback gates, single pulse, late clear,
I/O failures, persistent faults, unexpected enable, timer wrap and active refusal.
"""
from pathlib import Path
import os,subprocess,tempfile
ROOT=Path(__file__).resolve().parents[1]
s=(ROOT/'Core/Src/asda_a2_task.c').read_text()
a=s.index('static bool startup_prepare_drive(');b=s.index('{',a)+1;depth=1
while depth:
    depth+=(s[b]=='{')-(s[b]=='}');b+=1
function=s[a:b]
assert s.count('startup_prepare_drive()')==1,'startup helper must have exactly one boot call site'
fixture=r'''
#include "asda_a2_task.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
enum {SETUP_SDO=7,SETUP_INITIAL_STATE=9,SETUP_RESET=14,SETUP_STARTUP_CLEAR=19};
static uint32_t setup_error,last_abort;
static A2_Cycle cycle;
static struct {
 uint32_t sw,error,cw,now,clear_at,off_at;
 unsigned high_attempts,high_acks,low_writes,reports,reads,writes,preops;
 unsigned fail_read,fail_write;
 bool persistent,stuck_on,unexpected_on,fail_preop,fail_pulse_wait,fault_after_off;
 bool clear_on_low,selfclear_bit;
 uint32_t clear_delay,off_delay;
 char trace[512];unsigned trace_n;
} d;
static void mark(char c){assert(d.trace_n<sizeof(d.trace)-1);d.trace[d.trace_n++]=c;}
static void update(void) {
 if(d.off_at && (int32_t)(d.now-d.off_at)>=0 && !d.stuck_on){d.sw=d.error?0x0289:0x4201;d.off_at=0;}
 if(d.high_acks && !d.persistent && (int32_t)(d.now-d.clear_at)>=0 && (!d.clear_on_low || d.cw==0)){
  d.error=0;d.sw=d.unexpected_on?0x5607:0x4201;
 }
}
static uint32_t HAL_GetTick(void){return d.now;}
static bool read_value(uint16_t idx,uint8_t sub,uint8_t width,uint32_t *v){
 assert(sub==0 && width==2);++d.reads;
 if(d.fail_read && d.reads==d.fail_read){setup_error=SETUP_SDO;return false;}
 update();
 if(idx==0x6041)*v=d.sw;else if(idx==0x603F)*v=d.error;else if(idx==0x6040)*v=d.cw;else assert(0);
 return true;
}
static int sdo_exchange(uint16_t idx,uint8_t sub,uint32_t *v,uint8_t width,bool write){
 assert(idx==0x6040 && sub==0 && width==2 && write);
 assert(*v==0 || *v==0x80);++d.writes;
 if(*v==0x80){assert(!(d.sw&4));++d.high_attempts;assert(d.reports);mark('R');}
 else{++d.low_writes;mark('0');}
 if(d.fail_write && d.writes==d.fail_write){last_abort=0x06010000;return -1;}
 d.cw=*v;
 if(*v==0x80){++d.high_acks;d.clear_at=d.now+d.clear_delay;if(d.selfclear_bit)d.cw=0;}
 else if(d.sw&4){
  if(d.fault_after_off){d.sw=0x0289;d.error=0x6200;}
  else if(!d.stuck_on){if(d.off_delay)d.off_at=d.now+d.off_delay;else d.sw=d.error?0x0289:0x4201;}
 }
 update();return 0;
}
static bool write_verify(uint16_t idx,uint8_t sub,uint8_t width,uint32_t v){
 if(sdo_exchange(idx,sub,&v,width,true)){setup_error=SETUP_SDO;return false;}
 uint32_t got=0;return read_value(idx,sub,width,&got) && got==v;
}
static bool wait_ms(uint32_t ms){
 if(d.fail_pulse_wait && d.high_acks){setup_error=SETUP_RESET;return false;}
 d.now+=ms;update();return true;
}
static bool send_nmt(uint8_t cmd){assert(cmd==0x80 && !(d.sw&4) && d.cw==0);++d.preops;mark('P');return !d.fail_preop;}
static void fault_detail(void){assert(d.high_attempts==0 && (d.error || (d.sw&8)));++d.reports;mark('H');}
static void fresh(bool fault){memset(&d,0,sizeof(d));memset(&cycle,0,sizeof(cycle));setup_error=last_abort=0;
 d.now=100;d.sw=fault?0x0289:0x4201;d.error=fault?0x6200:0;d.cw=fault?15:0;}
'''
test=r'''
int main(void){
 fresh(false);assert(startup_prepare_drive());assert(!d.high_attempts && !d.low_writes && !d.reports);
 fresh(false);cycle.running=true;assert(!startup_prepare_drive() && !d.writes && !d.reads);
 fresh(true);
#if A2_STARTUP_CLEAR_FAULT
 assert(startup_prepare_drive());assert(d.high_attempts==1 && d.high_acks==1 && d.low_writes==2);
 assert(d.reports==1 && !strcmp(d.trace,"H0PR0") && d.cw==0 && !d.error && !(d.sw&12));
 fresh(true);d.selfclear_bit=true;assert(startup_prepare_drive() && d.high_acks==1 && d.cw==0);
 fresh(true);d.clear_on_low=true;assert(startup_prepare_drive() && d.high_acks==1 && d.cw==0);
 fresh(true);d.clear_delay=300;assert(startup_prepare_drive() && d.now>=420 && d.high_attempts==1);
 fresh(true);d.persistent=true;assert(!startup_prepare_drive() && d.high_attempts==1 && d.cw==0);
 assert(setup_error==SETUP_STARTUP_CLEAR && d.now<1300);
 fresh(false);d.sw=0x5607;d.cw=15;d.off_delay=50;assert(startup_prepare_drive());
 assert(!d.high_attempts && d.preops==1 && !(d.sw&4));
 fresh(false);d.sw=0x5607;d.cw=15;d.fault_after_off=true;assert(startup_prepare_drive());
 assert(d.reports==1 && d.high_attempts==1 && strchr(d.trace,'H')<strchr(d.trace,'R'));
 fresh(false);d.sw=0x5607;d.cw=15;d.stuck_on=true;assert(!startup_prepare_drive());
 assert(!d.high_attempts && !d.preops && setup_error==SETUP_STARTUP_CLEAR);
 fresh(true);d.fail_preop=true;assert(!startup_prepare_drive() && !d.high_attempts);
 fresh(true);d.fail_write=1;assert(!startup_prepare_drive() && !d.high_attempts);
 fresh(true);d.fail_write=2;assert(!startup_prepare_drive());assert(d.high_attempts==1 && !d.high_acks && d.cw==0);
 fresh(true);d.fail_pulse_wait=true;assert(!startup_prepare_drive() && d.cw==0 && setup_error==SETUP_RESET);
 fresh(true);d.fail_write=3;assert(!startup_prepare_drive() && d.high_attempts==1);
 fresh(true);d.unexpected_on=true;assert(!startup_prepare_drive() && setup_error==SETUP_STARTUP_CLEAR);
 fresh(true);d.fail_read=1;assert(!startup_prepare_drive() && !d.writes && !d.reports);
 fresh(true);d.fail_read=7;assert(!startup_prepare_drive() && d.high_attempts==0);
 fresh(true);d.now=UINT32_MAX-50;d.clear_delay=200;assert(startup_prepare_drive() && d.high_attempts==1);
 fresh(true);d.now=UINT32_MAX-50;d.persistent=true;assert(!startup_prepare_drive() && d.high_attempts==1);
 puts("PASS boot-only clear: before-reset report, OFF, one pulse, ACK/self-clear, delayed clear, failures/timeouts/wrap, active refusal, no enable writes");
#else
 assert(!startup_prepare_drive() && d.reports==1 && d.high_attempts==0 && d.cw==0);
 puts("PASS boot fault clear disabled: report and OFF only, no pulse or enable");
#endif
 return 0;
}
'''
with tempfile.TemporaryDirectory(prefix='a2-startup-clear-') as t:
    c=Path(t)/'test.c';c.write_text(fixture+function+test);binary=Path(t)/'test'
    for enabled in [1,0]:
        cmd=[os.environ.get('CC','gcc'),'-std=gnu11','-Wall','-Wextra','-Werror',
             '-fsanitize=address,undefined','-DA2_STARTUP_CLEAR_FAULT='+str(enabled),
             '-I'+str(ROOT/'Core/Inc'),str(c),'-o',str(binary)]
        subprocess.run(cmd,check=True)
        env=os.environ.copy();env['ASAN_OPTIONS']='detect_leaks=0'
        subprocess.run([str(binary)],check=True,env=env)
