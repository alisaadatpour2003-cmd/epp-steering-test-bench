#include "asda_a2_task.h"
#include "asda_a2_profile.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <limits.h>
static A2_Waypoint table[A2_SINE_TABLE_POINTS];
int main(void) {
 assert(A2_CYCLE_US==1000 && A2_LINK_TX_TIMEOUT_US==1000);
 assert(A2_TEST_DURATION_MS==300000 && A2_SINE_CYCLES==30);
 assert(A2_SINE_TABLE_POINTS==10001 && A2_SINE_POINT_COUNT==300001);
 assert(sizeof(table)==80008); /* Reused storage, not a 2.4 MB five-minute table. */
 A2_Cycle c;assert(A2_CycleInit(&c,1000,40));assert(A2_CycleStart(&c,0,-4));
 A2_CycleFeedback(&c,0,0x4201,0,-4);
 for(uint32_t t=1000;t<=3000000;t+=1000) {
  A2_CycleTick(&c,t);A2_CycleFeedback(&c,t,0x4201,0,-4);
 }
 assert(A2_CycleEnableHold(&c,3000000));A2_CycleFeedback(&c,3000000,0x5607,0,-4);
 int32_t amplitude=0;assert(A2_SineAmplitude(32000000,30000,&amplitude));
 assert(A2_BuildSine(table,A2_SINE_TABLE_POINTS,-4,amplitude,1));
 assert(!A2_CycleStartRepeatedTrajectory(&c,table,A2_SINE_TABLE_POINTS,UINT32_MAX));
 assert(A2_CycleStartRepeatedTrajectory(&c,table,A2_SINE_TABLE_POINTS,A2_SINE_CYCLES));
 assert(c.trajectory_count==300001 && c.trajectory_storage_count==10001);
 int32_t previous=-4;uint32_t first=0,last=0;
 for(uint32_t i=0;i<A2_SINE_POINT_COUNT;++i) {
  uint32_t now=3001000+i*1000;A2_CycleTick(&c,now);A2_CycleOnSync(&c);
  if(i==0)first=now;
  last=now;
  assert(c.trajectory_index==i+1 && c.difference==0 && !c.fault);
  uint32_t slot=i==A2_SINE_POINT_COUNT-1?A2_SINE_TABLE_POINTS-1:i%(A2_SINE_TABLE_POINTS-1);
  assert(c.target==table[slot].position);
  if(i%10000==0)assert(c.target==-4);
  assert(llabs((long long)c.target-previous)<2000);previous=c.target;
  /* Ideal peer fixture; this is NOT a physical CAN acknowledgement. */
  c.sync_confirmed=c.sync_requests;A2_CycleFeedback(&c,now,0x5607,0,c.target);
 }
 assert(last-first==300000000 && c.target==-4 && c.final_point_pending && c.trajectory_active);
 A2_CycleOnSync(&c);assert(c.final_ack_wait && c.trajectory_active);
 c.sync_confirmed=c.final_sync_goal;A2_CycleTick(&c,last+1000);
 assert(!c.trajectory_active && !c.fault);
 puts("PASS 1 kHz five-minute supervisor simulation: 300001 points, 30 continuous sine periods, 80008-byte table, final acknowledgement gate");
 return 0;
}
