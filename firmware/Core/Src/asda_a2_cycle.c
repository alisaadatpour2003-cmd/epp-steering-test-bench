#include "asda_a2_cycle.h"
#include <stddef.h>
#include <string.h>

bool A2_CycleInit(A2_Cycle *c,uint32_t period,uint32_t budget) {
 if (!c || period<1000u || period>20000u || period%1000u) return false;
 memset(c,0,sizeof(*c));c->period_us=period;c->tick_budget_us=budget;
 c->feedback_timeout_us=100000u;c->max_drift_puu=100000;
 return true;
}
bool A2_CycleStart(A2_Cycle *c,uint32_t now,int32_t q) {
 if (!c || c->running || c->fault) return false;
 c->running=true;c->now_us=now;c->start_us=now;c->target=q;
 c->wanted_cw=0;c->confirmed_cw=0;c->have_feedback=false;c->seen_lock=false;
 c->ever_enabled=false;c->active_seen=false;c->trajectory_active=false;
 c->final_point_pending=false;c->final_ack_wait=false;
 return true;
}
void A2_CycleFault(A2_Cycle *c, uint32_t mask) {
    uint32_t new_fault = mask & ~c->fault;
    if (c->fault==0u && mask!=0u) {
        c->fault_target=c->target;
        c->fault_actual=c->actual;
        c->fault_difference=c->difference;
        c->fault_us=c->now_us;
    }
    c->fault |= mask;
    c->wanted_cw = 0u;
    if (new_fault == 0u) return; /* Repeated faults must not cancel fresh OFF cycles. */
    /* The adapter pauses SYNC and primes OFF through native TPDO on a fault. */
    c->trajectory_active = false;
    c->final_point_pending=false;c->final_ack_wait=false;
    c->trajectory = NULL;
    c->trajectory_count = 0u;
    c->trajectory_index = 0u;
    c->difference = 0;
}

void A2_CycleFeedback(A2_Cycle *c, uint32_t now_us, uint16_t sw,
                      uint16_t error, int32_t actual) {
    if (!c->running) return;
    c->now_us = now_us;
    c->sw = sw;
    c->error = error;
    c->actual = actual;
    c->feedback_us = now_us;
    c->have_feedback = true;
    ++c->feedback_count;
    if ((sw & 0x0008u) != 0u || error != 0u) {
        A2_CycleFault(c, A2_FAULT_DRIVE);
    }
    if ((sw & 0x4000u) != 0u) {
        if (!c->seen_lock) c->lock_since_us = now_us;
        c->seen_lock = true;
    } else if (c->seen_lock) {
        A2_CycleFault(c, A2_FAULT_SYNC_LOST);
    }
    if (!c->ever_enabled && (sw & 0x0004u) != 0u) {
        A2_CycleFault(c, A2_FAULT_STATE);
    }
    if (c->wanted_cw != 0u) {
        if ((sw & 0x5004u) == 0x5004u) c->active_seen = true;
        else if (c->active_seen) A2_CycleFault(c, A2_FAULT_STATE);
        int64_t drift = (int64_t)actual - (int64_t)c->target;
        if (drift > c->max_drift_puu || drift < -(int64_t)c->max_drift_puu) {
            A2_CycleFault(c, A2_FAULT_DRIFT);
        }
    }
}

bool A2_CycleLockReady(const A2_Cycle *c, uint32_t stable_us) {
    return c->running && c->fault == 0u && c->have_feedback &&
           c->seen_lock && (c->sw & 0x4000u) != 0u &&
           (c->sw & 0x0008u) == 0u && c->error == 0u &&
           (uint32_t)(c->now_us - c->feedback_us) < c->feedback_timeout_us &&
           (uint32_t)(c->now_us - c->lock_since_us) >= stable_us;
}

bool A2_CycleRefreshTarget(A2_Cycle *c) {
    if (!A2_CycleLockReady(c, 0u) || c->wanted_cw != 0u ||
        (c->sw & 0x0004u) != 0u) return false;
    c->target = c->actual;
    return true;
}

bool A2_CycleEnableHold(A2_Cycle *c, uint32_t stable_us) {
    if (!A2_CycleLockReady(c, stable_us) || c->ever_enabled ||
        (c->sw & 0x0004u) != 0u) return false;
    c->wanted_cw = 0x000Fu; /* Delta interface B: bit 4 is not an IP enable. */
    c->ever_enabled = true;
    return true;
}

bool A2_CycleStartTrajectory(A2_Cycle *c, const A2_Waypoint *points,
                             uint32_t count) {
    return A2_CycleStartRepeatedTrajectory(c,points,count,1u);
}
bool A2_CycleStartRepeatedTrajectory(A2_Cycle *c,const A2_Waypoint *points,
                                     uint32_t count,uint32_t repeats) {
    if (c == NULL || points == NULL || count < 2u || !c->running ||
        repeats==0u || (uint64_t)(count-1u)*repeats+1u>UINT32_MAX ||
        c->fault != 0u || c->wanted_cw != 0x000Fu || !c->active_seen ||
        (c->sw & 0x5004u) != 0x5004u || c->trajectory_active ||
        points[0].position != c->target || points[0].difference != 0 ||
        points[count-1u].difference != 0 ||
        (repeats>1u && points[count-1u].position!=points[0].position)) {
        return false;
    }
    c->trajectory = points;
    c->trajectory_storage_count=count;
    c->trajectory_count = (count-1u)*repeats+1u;
    c->trajectory_index = 0u;
    c->trajectory_active = true;
    c->final_point_pending = false;
    return true;
}

bool A2_CycleTrajectoryActive(const A2_Cycle *c) {
    return c != NULL && c->trajectory_active;
}

void A2_CycleRequestOff(A2_Cycle *c) {
    c->wanted_cw = 0u;
    c->trajectory_active = false;
    c->final_point_pending=false;c->final_ack_wait=false;
    c->trajectory = NULL;
    c->trajectory_count = 0u;
    c->trajectory_index = 0u;
    c->difference = 0;
}

void A2_CycleHalt(A2_Cycle *c) {
    c->wanted_cw = 0u;
    c->running = false;
    c->trajectory_active = false;
    c->final_point_pending=false;c->final_ack_wait=false;
    c->trajectory = NULL;
    c->trajectory_count = 0u;
    c->trajectory_index = 0u;
    c->difference = 0;
}

void A2_CycleTick(A2_Cycle *c,uint32_t now) {
 uint32_t error=0;
 if(c->tick_seen) {
  uint32_t dt=now-c->last_tick_us;error=dt>1000u?dt-1000u:1000u-dt;
  if(error>c->max_tick_error_us)c->max_tick_error_us=error;
 }
 c->last_tick_us=now;c->now_us=now;c->tick_seen=true;++c->ticks;
 if(!c->running)return;
 if(c->final_ack_wait && c->sync_confirmed>=c->final_sync_goal) {
  c->final_ack_wait=false;c->trajectory_active=false;c->trajectory=NULL;
 }
 if(error>c->tick_budget_us)A2_CycleFault(c,A2_FAULT_TICK);
 uint32_t ref=c->have_feedback?c->feedback_us:c->start_us;
 if((uint32_t)(now-ref)>=c->feedback_timeout_us)A2_CycleFault(c,A2_FAULT_RX_TIMEOUT);
}
void A2_CycleOnSync(A2_Cycle *c) {
 if(!c->running)return;
 ++c->sync_requests;
 /* Last reference, primed during the previous SYNC, is now applied by drive. */
 if(c->final_point_pending) {
  c->final_sync_goal=c->sync_requests;c->final_ack_wait=true;c->final_point_pending=false;
 }
 if(c->fault || !c->wanted_cw || !c->trajectory_active || c->final_ack_wait)return;
 if(c->trajectory_index>=c->trajectory_count){A2_CycleFault(c,A2_FAULT_STATE);return;}
 uint32_t i=c->trajectory_index++;
 uint32_t at=(i==c->trajectory_count-1u)?c->trajectory_storage_count-1u:
             i%(c->trajectory_storage_count-1u);
 const A2_Waypoint *point=&c->trajectory[at];
 c->target=point->position;c->difference=point->difference;
 if(c->trajectory_index==c->trajectory_count)c->final_point_pending=true;
}
