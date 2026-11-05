#!/usr/bin/env python3
"""Exercise the actual TX snapshot function with mock registers on the host.

This checks first-cause retention. It does not emulate physical CAN, register
read side effects, STM32 interrupt priorities or the application's TX guards.
"""
from pathlib import Path
import os
import subprocess
import tempfile

ROOT=Path(__file__).resolve().parents[1]

def main():
    source=(ROOT/'Core/Src/asda_a2_task.c').read_text()
    start=source.index('static void native_tx_fault(')
    brace=source.index('{',start);depth=1;end=brace+1
    while depth:
        depth+=(source[end]=='{')-(source[end]=='}');end+=1
    function=source[start:end]
    fixture=r'''
#include "asda_a2_task.h"
#include <assert.h>
#include <string.h>
#include <stdio.h>
typedef struct {uint32_t PSR,ECR,IR,CCCR,TXFQS,TXEFS,RXF0S,TXBRP,TXBTO;} MockRegisters;
static MockRegisters regs;
static struct {MockRegisters *Instance;uint32_t ErrorCode;} hfdcan2={&regs,0};
static struct {uint16_t CANerrorStatus;} module;
static struct {__typeof__(module) *CANmodule;} stack={&module};
static struct {__typeof__(stack) *canOpenStack;} node={&stack};
static A2_Cycle cycle;
static ASDA_A2_TxFault tx_fault;
static ASDA_A2_LinkRecovery link_recovery;
static uint32_t mono_us,native_last_sync_request_us;
static uint32_t irq_lock(void) {return 0;}
static void irq_unlock(uint32_t previous) {(void)previous;}
'''
    test=r'''
int main(void) {
 for(uint32_t source=1;source<=6;++source) {
  memset(&tx_fault,0,sizeof(tx_fault));
  assert(A2_CycleInit(&cycle,10000,40));assert(A2_CycleStart(&cycle,0,-1614));
  cycle.sw=0x5607;cycle.wanted_cw=15;cycle.actual=-1618;
  cycle.pdo_requests=316;cycle.pdo_confirmed=316;
  cycle.sync_requests=315;cycle.sync_confirmed=315;
  mono_us=3150000;native_last_sync_request_us=3149000;
  regs.PSR=3;regs.ECR=0x102;module.CANerrorStatus=2;hfdcan2.ErrorCode=0x08000000;
  link_recovery.observed=1;link_recovery.tx_started_us=mono_us-1001u;
  link_recovery.pending_mask=0xC0;regs.TXBRP=0;regs.TXBTO=0xC0;
  native_tx_fault(source,1234);
  assert(tx_fault.source==source && tx_fault.detail==1234);
  assert(tx_fault.cw==15 && tx_fault.sw==0x5607 && tx_fault.psr==3);
  assert(tx_fault.hal_error==0x08000000 && tx_fault.can_error==2);
  assert(tx_fault.link_age_us==1001 && tx_fault.link_pending_mask==0xC0);
  assert(tx_fault.txbrp==0 && tx_fault.txbto==0xC0);
  assert(tx_fault.pdo_confirmed==316 && tx_fault.sync_confirmed==315 && tx_fault.sync_age_us==1000);
  assert(cycle.fault==A2_FAULT_TX && cycle.wanted_cw==0);
  ASDA_A2_TxFault first=tx_fault;
  regs.PSR=0x80;mono_us+=10000;native_tx_fault(6,5678);
  assert(memcmp(&first,&tx_fault,sizeof(first))==0);
 }
 memset(&tx_fault,0,sizeof(tx_fault));
 assert(A2_CycleInit(&cycle,10000,40));assert(A2_CycleStart(&cycle,0,0));
 A2_CycleFault(&cycle,A2_FAULT_DRIVE);native_tx_fault(6,1234);
 assert(tx_fault.source==0); /* Earlier non-TX failure keeps precedence. */
 puts("PASS TX snapshot: all six source tags, original CW/registers/counters, first cause retained");
 return 0;
}
'''
    # Every application TX fault must pass through the first-cause recorder.
    assert source.count('A2_CycleFault(&cycle,A2_FAULT_TX)')==1
    with tempfile.TemporaryDirectory(prefix='a2-tx-snapshot-') as temp:
        c=Path(temp)/'test.c';binary=Path(temp)/'test'
        c.write_text(fixture+function+test)
        command=[os.environ.get('CC','gcc'),'-std=gnu11','-Wall','-Wextra','-Werror',
                 '-fsanitize=address,undefined','-I'+str(ROOT/'Core/Inc'),str(c),
                 str(ROOT/'Core/Src/asda_a2_cycle.c'),'-o',str(binary)]
        subprocess.run(command,check=True)
        env=os.environ.copy();env['ASAN_OPTIONS']='detect_leaks=0'
        subprocess.run([str(binary)],check=True,env=env)

if __name__=='__main__':main()
