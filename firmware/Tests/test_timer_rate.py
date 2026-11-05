#!/usr/bin/env python3
"""Actual hardware-rate check with all H743 APB/TIMPRE combinations."""
from pathlib import Path
import subprocess,tempfile,os
ROOT=Path(__file__).resolve().parents[1]
s=(ROOT/'Core/Src/asda_a2_task.c').read_text();a=s.index('static bool nominal_timer_ok(');b=s.index('{',a)+1;depth=1
while depth:depth+=(s[b]=='{')-(s[b]=='}');b+=1
fixture=r'''
#include <stdint.h>
#include <stdbool.h>
#include <stdio.h>
#include <assert.h>
#define RCC_D2CFGR_D2PPRE1 7u
#define RCC_D2CFGR_D2PPRE1_Pos 0u
#define RCC_CFGR_TIMPRE 1u
#define TIM_CR1_CEN 1u
#define TIM_DIER_UIE 1u
static struct {uint32_t CFGR,D2CFGR;} regs;
#define RCC (&regs)
static struct {uint32_t PSC,ARR,CR1,DIER;} timer;
static struct {__typeof__(timer) *Instance;} htim7={&timer};
static uint32_t pclk;
static uint32_t HAL_RCC_GetPCLK1Freq(void){return pclk;}
'''
test=r'''
int main(void) {
 const unsigned div[8]={1,1,1,1,2,4,8,16};
 for(unsigned pre=0;pre<2;++pre)for(unsigned p=0;p<8;++p) {
  regs.CFGR=pre;regs.D2CFGR=p;pclk=240000000u/div[p];
  /* Expected per RM0433, independently expressed as HCLK/APB divisors. */
  uint32_t expected=pre?(div[p]<=4?240000000u:4u*pclk):(div[p]==1?pclk:2u*pclk);
  timer.PSC=expected/10000u-1u;timer.ARR=9;timer.CR1=timer.DIER=1;
  assert(nominal_timer_ok());++timer.ARR;assert(!nominal_timer_ok());--timer.ARR;
  timer.DIER=0;assert(!nominal_timer_ok());timer.DIER=1;
  timer.CR1=0;assert(!nominal_timer_ok());timer.CR1=1;
 }
 regs.CFGR=0;regs.D2CFGR=4;pclk=120000000;timer.PSC=23999;timer.ARR=9;timer.CR1=timer.DIER=1;
 assert(nominal_timer_ok());pclk=119999999;assert(!nominal_timer_ok());pclk=0;assert(!nominal_timer_ok());
 puts("PASS TIM7 live rate check: all APB1/TIMPRE cases, exact divisibility, stopped/IRQ-disabled refusal");
}
'''
with tempfile.TemporaryDirectory(prefix='a2-timer-rate-') as tmp:
 c=Path(tmp)/'test.c';c.write_text(fixture+s[a:b]+test);exe=Path(tmp)/'test'
 subprocess.run([os.environ.get('CC','gcc'),'-std=gnu11','-Wall','-Wextra','-Werror','-fsanitize=address,undefined',str(c),'-o',str(exe)],check=True)
 env=os.environ.copy();env["ASAN_OPTIONS"]="detect_leaks=0"
 subprocess.run([str(exe)],check=True,env=env)
