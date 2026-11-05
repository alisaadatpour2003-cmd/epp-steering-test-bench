#!/usr/bin/env python3
"""Test actual application link-recovery functions against mock CAN registers.

Uses production C bodies, real motion supervisor and application header.
Physical CAN, STM32 register side effects and IRQ latency require board tests.
"""
from pathlib import Path
import os
import subprocess
import tempfile

ROOT=Path(__file__).resolve().parents[1]

def extract(source,name):
    start=source.index(name+'(')
    start=source.rfind('\n',0,start)+1
    brace=source.index('{',start);end=brace+1;depth=1
    while depth:
        depth+=(source[end]=='{')-(source[end]=='}');end+=1
    return source[start:end]

def main():
    source=(ROOT/'Core/Src/asda_a2_task.c').read_text()
    bodies='\n'.join(extract(source,name) for name in [
        'native_tx_fault','native_try_link_recovery','native_poll_link_recovery',
        'CO_app_STM32_CANerror'])
    fixture=r'''
#include "asda_a2_task.h"
#include <assert.h>
#include <string.h>
#include <stdio.h>
#define HAL_FDCAN_ERROR_PROTOCOL_ARBT 0x08000000u
#define FDCAN_IT_RX_FIFO0_MESSAGE_LOST 8u
#define FDCAN_IT_RX_FIFO1_MESSAGE_LOST 128u
#define FDCAN_PSR_BO (1u<<7)
#define FDCAN_PSR_EW (1u<<6)
#define FDCAN_PSR_EP (1u<<5)
#define FDCAN_CCCR_DAR (1u<<6)
#define CO_CAN_ERR_WARN_PASSIVE 0x0303u
typedef struct {uint32_t PSR,ECR,IR,CCCR,TXFQS,TXEFS,RXF0S,TXBRP,TXBTO;} MockRegs;
static MockRegs regs;
static struct {MockRegs *Instance;uint32_t ErrorCode;} hfdcan2={&regs,0};
static struct {uint16_t CANerrorStatus;} module;
static struct {__typeof__(module) *CANmodule;} stack={&module};
static struct {__typeof__(stack) *canOpenStack;} node={&stack};
static A2_Cycle cycle;
static ASDA_A2_TxFault tx_fault;
static ASDA_A2_LinkRecovery link_recovery;
static uint32_t mono_us,native_last_sync_request_us;
static uint32_t irq_lock(void) {return 0;}
static void irq_unlock(uint32_t old) {(void)old;}
'''
    tests=r'''
static void fresh(void) {
 memset(&regs,0,sizeof(regs));memset(&tx_fault,0,sizeof(tx_fault));
 memset(&link_recovery,0,sizeof(link_recovery));module.CANerrorStatus=0;
 mono_us=3921999;native_last_sync_request_us=mono_us;
 assert(A2_CycleInit(&cycle,A2_CYCLE_US,40));assert(A2_CycleStart(&cycle,mono_us,-2580500));
 cycle.wanted_cw=15;cycle.sw=0x5607;cycle.actual=-2580500;
 cycle.ever_enabled=true;
 cycle.pdo_requests=353;cycle.pdo_confirmed=352;
 cycle.sync_requests=352;cycle.sync_confirmed=351;
 regs.PSR=0x716;regs.ECR=0x10100;regs.TXBRP=0xC0;
 hfdcan2.ErrorCode=HAL_FDCAN_ERROR_PROTOCOL_ARBT;
}
static void sent(void) {
 cycle.pdo_confirmed=cycle.pdo_requests;cycle.sync_confirmed=cycle.sync_requests;
 regs.TXBRP=0;regs.TXBTO=0xC0;
}
static void feedback(void) {
 A2_CycleFeedback(&cycle,mono_us,0x5607,0,-2580500);
}
static void event(uint32_t lec) {
 hfdcan2.ErrorCode=HAL_FDCAN_ERROR_PROTOCOL_ARBT;regs.PSR=0x710u|lec;
 CO_app_STM32_CANerror(hfdcan2.ErrorCode);
}
int main(void) {
 /* Exact CRC log case must not trigger OFF, and no ACK is invented. */
 fresh();CO_app_STM32_CANerror(0x08000000);
 assert(!cycle.fault && cycle.wanted_cw==15 && link_recovery.pending);
 assert(link_recovery.observed==1 && link_recovery.crc==1 && !link_recovery.ack);
 assert(link_recovery.first_psr==0x716 && link_recovery.first_ecr==0x10100);
 assert(hfdcan2.ErrorCode==0 && cycle.pdo_confirmed==352 && cycle.sync_confirmed==351);
 sent();mono_us+=1000;native_poll_link_recovery();
 assert(!link_recovery.tx_pending && link_recovery.pending && !link_recovery.recovered);
 mono_us+=10000;feedback();native_poll_link_recovery();
 assert(!cycle.fault && !link_recovery.pending && link_recovery.recovered==1);
 /* Recurring isolated errors and short bursts have no lifetime event limit. */
 for(unsigned i=0;i<20;++i) {
  event(i%2?3:6);mono_us+=100;event(1);mono_us+=900;
  feedback();native_poll_link_recovery();assert(!cycle.fault && !link_recovery.pending);
 }
 assert(link_recovery.observed==41 && link_recovery.recovered==21);
 assert(link_recovery.ack==10 && link_recovery.crc==11 && link_recovery.other==20);
 assert(link_recovery.first_psr==0x716); /* First diagnostic survives recovery. */
 /* Fresh feedback alone cannot invent successful transmission. */
 fresh();event(3);feedback();mono_us+=A2_LINK_TX_TIMEOUT_US;
 native_poll_link_recovery();assert(tx_fault.source==A2_TX_LINK_TX_TIMEOUT && cycle.wanted_cw==0);
 fresh();event(3);cycle.pdo_confirmed=353;cycle.sync_confirmed=352;
 mono_us+=A2_LINK_TX_TIMEOUT_US;native_poll_link_recovery();assert(tx_fault.source==A2_TX_LINK_TX_TIMEOUT);
 fresh();event(3);regs.TXBRP=0;regs.TXBTO=0xC0;
 mono_us+=A2_LINK_TX_TIMEOUT_US;native_poll_link_recovery();assert(tx_fault.source==A2_TX_LINK_TX_TIMEOUT);
 fresh();event(3);sent();feedback();mono_us+=A2_LINK_TX_TIMEOUT_US;native_poll_link_recovery();
 assert(!cycle.fault && link_recovery.recovered==1);
 /* Reproduce the user's 0x3E9 (1001 us) boundary with real confirmations. */
 fresh();event(3);sent();feedback();mono_us+=A2_LINK_TX_TIMEOUT_US+1u;native_poll_link_recovery();
 assert(!cycle.fault && link_recovery.recovered==1);

 /* Slack is bounded, and applies only to completed transfers. */
 fresh();event(3);sent();feedback();mono_us+=A2_LINK_TX_TIMEOUT_US+A2_LINK_TX_POLL_SLACK_US;
 native_poll_link_recovery();assert(!cycle.fault && link_recovery.recovered==1);
 fresh();event(3);sent();feedback();mono_us+=A2_LINK_TX_TIMEOUT_US+A2_LINK_TX_POLL_SLACK_US+1u;
 native_poll_link_recovery();assert(tx_fault.source==A2_TX_LINK_TX_TIMEOUT && !link_recovery.recovered);
 assert(tx_fault.link_age_us==A2_LINK_TX_TIMEOUT_US+A2_LINK_TX_POLL_SLACK_US+1u);
 assert(tx_fault.txbrp==0 && tx_fault.txbto==0xC0 && tx_fault.link_pending_mask==0xC0);
 fresh();event(3);feedback();mono_us+=A2_LINK_TX_TIMEOUT_US+1u;
 native_poll_link_recovery();assert(tx_fault.source==A2_TX_LINK_TX_TIMEOUT);
 fresh();event(3);cycle.pdo_confirmed=353;cycle.sync_confirmed=352;
 mono_us+=A2_LINK_TX_TIMEOUT_US+1u;native_poll_link_recovery();assert(tx_fault.source==A2_TX_LINK_TX_TIMEOUT);
 fresh();event(3);regs.TXBRP=0;regs.TXBTO=0xC0;
 mono_us+=A2_LINK_TX_TIMEOUT_US+1u;native_poll_link_recovery();assert(tx_fault.source==A2_TX_LINK_TX_TIMEOUT);
 /* Wrapped time cannot bypass either boundary. */
 fresh();mono_us=UINT32_MAX-500u;event(3);sent();feedback();
 mono_us+=A2_LINK_TX_TIMEOUT_US+1u;native_poll_link_recovery();assert(!cycle.fault && link_recovery.recovered==1);
 fresh();mono_us=UINT32_MAX-500u;event(3);feedback();
 mono_us+=A2_LINK_TX_TIMEOUT_US;native_poll_link_recovery();assert(tx_fault.source==A2_TX_LINK_TX_TIMEOUT);
 /* Bursts do not renew TX or receive deadlines. */
 fresh();event(6);uint32_t original=mono_us;mono_us+=A2_LINK_TX_TIMEOUT_US/2u;event(6);
 assert(link_recovery.started_us==original && link_recovery.tx_started_us==original);
 mono_us=original+A2_LINK_TX_TIMEOUT_US;native_poll_link_recovery();assert(cycle.fault==A2_FAULT_TX);
 fresh();sent();event(6);original=mono_us;
 for(unsigned i=1;i<10;++i) {mono_us=original+i*10000;event(6);native_poll_link_recovery();}
 assert(!cycle.fault && link_recovery.started_us==original);
 mono_us=original+100000;native_poll_link_recovery();
 assert(tx_fault.source==A2_TX_LINK_RX_TIMEOUT && cycle.wanted_cw==0);
 /* A new TX can start during a pending RX epoch; it gets its own bounded wait. */
 fresh();sent();event(6);mono_us+=10000;
 ++cycle.pdo_requests;regs.TXBRP=0x40;regs.TXBTO=0;event(3);
 assert(link_recovery.tx_pending && link_recovery.tx_started_us==mono_us);
 sent();mono_us+=1000;feedback();native_poll_link_recovery();assert(!cycle.fault && !link_recovery.pending);
 /* A late receive cannot turn an expired recovery into a success. */
 fresh();sent();event(6);mono_us+=100001;feedback();native_poll_link_recovery();
 assert(tx_fault.source==A2_TX_LINK_RX_TIMEOUT && !link_recovery.recovered);
 /* PSR type may have been consumed: record unknown; don't misclassify as ACK. */
 fresh();sent();event(7);event(0);assert(link_recovery.unknown==2 && !cycle.fault);
 /* Other HAL errors, disabled retry, confined bus, and overflow remain fatal. */
 const uint32_t bad[]={6|FDCAN_PSR_BO};
 for(unsigned i=0;i<1;++i) {
  fresh();regs.PSR=bad[i];CO_app_STM32_CANerror(0x08000000);
  assert(cycle.fault==A2_FAULT_TX && tx_fault.source==A2_TX_PORT_ERROR_HOOK);
 }
 fresh();CO_app_STM32_CANerror(0x10000000);assert(cycle.fault==A2_FAULT_TX);
 fresh();CO_app_STM32_CANerror(0x08000100);assert(cycle.fault==A2_FAULT_TX);
 fresh();module.CANerrorStatus=8;event(6);assert(cycle.fault==A2_FAULT_TX);
 /* User trace: TEC=97, EW=1, no bus-off; confinement is advisory while ACKs recover. */
 fresh();regs.PSR=0x75Cu;regs.ECR=0x10061;module.CANerrorStatus=1;
 CO_app_STM32_CANerror(0x08000000);assert(!cycle.fault && cycle.wanted_cw==15);
 sent();mono_us+=1000;feedback();native_poll_link_recovery();assert(!cycle.fault && link_recovery.recovered==1);
 fresh();regs.PSR=0x736u;module.CANerrorStatus=0x303;
 CO_app_STM32_CANerror(0x08000000);assert(!cycle.fault);sent();mono_us+=1000;feedback();native_poll_link_recovery();assert(!cycle.fault);
 /* Passive state never bypasses an actual missing ACK deadline. */
 fresh();regs.PSR=0x736;module.CANerrorStatus=0x303;CO_app_STM32_CANerror(0x08000000);
 mono_us+=A2_LINK_TX_TIMEOUT_US;native_poll_link_recovery();assert(cycle.fault==A2_FAULT_TX);
 fresh();regs.CCCR=FDCAN_CCCR_DAR;event(6);assert(cycle.fault==A2_FAULT_TX);
 fresh();CO_app_STM32_CANerror(FDCAN_IT_RX_FIFO0_MESSAGE_LOST);assert(cycle.fault==A2_FAULT_FIFO);
 fresh();event(6);A2_CycleFault(&cycle,A2_FAULT_DRIVE);native_poll_link_recovery();
 assert(!link_recovery.pending && !link_recovery.recovered && cycle.wanted_cw==0);
 /* Existing drive, feedback-age, SYNC and tracking guards are effective. */
 fresh();sent();event(6);A2_CycleFeedback(&cycle,mono_us,0x560F,0,-2580500);
 assert(cycle.fault&A2_FAULT_DRIVE);
 fresh();sent();event(6);cycle.seen_lock=true;A2_CycleFeedback(&cycle,mono_us,0x1607,0,-2580500);
 assert(cycle.fault&A2_FAULT_SYNC_LOST);
 fresh();sent();event(6);A2_CycleFeedback(&cycle,mono_us,0x5607,0,-2480499);
 assert(cycle.fault&A2_FAULT_DRIFT);
 fresh();sent();event(6);original=mono_us;
 for(unsigned i=1;i<=100;++i) {mono_us=original+1000*i;A2_CycleTick(&cycle,mono_us);native_poll_link_recovery();}
 assert(cycle.fault==A2_FAULT_RX_TIMEOUT && cycle.wanted_cw==0 && !link_recovery.pending);
 /* Unsigned time and cyclic-counter wrap cannot bypass the confirmations. */
 fresh();mono_us=0xFFFFFF00u;cycle.pdo_requests=0;cycle.pdo_confirmed=UINT32_MAX;
 cycle.sync_requests=UINT32_MAX;cycle.sync_confirmed=UINT32_MAX-1u;
 event(3);sent();mono_us+=1000;feedback();native_poll_link_recovery();
 assert(link_recovery.recovered==1 && !cycle.fault);
 puts("PASS LINK boundary: confirmed +1 us/+40 us accepted; +41 us rejected; unconfirmed original deadline; wrap; user CRC case, repeated ACK/CRC, burst deadlines, real TX + fresh RX fences, fatal states, supervisor guards, wrap");
 return 0;
}
'''
    with tempfile.TemporaryDirectory(prefix='a2-link-recovery-') as temp:
        c=Path(temp)/'test.c';binary=Path(temp)/'test';c.write_text(fixture+bodies+tests)
        command=[os.environ.get('CC','gcc'),'-std=gnu11','-Wall','-Wextra','-Werror',
                 '-DA2_CYCLE_US=10000u','-fsanitize=address,undefined','-I'+str(ROOT/'Core/Inc'),str(c),
                 str(ROOT/'Core/Src/asda_a2_cycle.c'),'-o',str(binary)]
        env=os.environ.copy();env['ASAN_OPTIONS']='detect_leaks=0'
        for period in [10000,1000]:
            flags=[('-DA2_CYCLE_US='+str(period)+'u') if a.startswith('-DA2_CYCLE_US=') else a for a in command]
            subprocess.run(flags,check=True)
            subprocess.run([str(binary)],check=True,env=env)
            print('PASS recovery at cycle',period,'us')

if __name__=='__main__':main()
