#ifndef ASDA_A2_CYCLE_H
#define ASDA_A2_CYCLE_H
#include <stdbool.h>
#include <stdint.h>
/* Motion supervisor only. CANopenNode owns all CAN/PDO/SYNC services. */
enum {
 A2_FAULT_TICK=1u<<0, A2_FAULT_TX=1u<<1, A2_FAULT_RX_TIMEOUT=1u<<2,
 A2_FAULT_DRIVE=1u<<3, A2_FAULT_SYNC_LOST=1u<<4, A2_FAULT_DRIFT=1u<<5,
 A2_FAULT_OTHER_SYNC=1u<<6, A2_FAULT_FIFO=1u<<7, A2_FAULT_WIRE_TIME=1u<<8,
 A2_FAULT_STACK=1u<<9, A2_FAULT_FORMAT=1u<<10, A2_FAULT_STATE=1u<<11,
 A2_FAULT_REQUEST=1u<<12, A2_FAULT_HEARTBEAT=1u<<13, A2_FAULT_LOG=1u<<14
};
typedef struct {int32_t position;int16_t difference;} A2_Waypoint;
typedef struct {
 uint32_t period_us,tick_budget_us,feedback_timeout_us;
 uint32_t now_us,last_tick_us,start_us,feedback_us,lock_since_us;
 uint32_t fault,ticks,max_tick_error_us,feedback_count;
 uint32_t pdo_requests,pdo_confirmed,sync_requests,sync_confirmed,skipped_sync;
 int32_t target,actual,max_drift_puu;
 const A2_Waypoint *trajectory;
 uint32_t trajectory_count,trajectory_index,trajectory_storage_count;
 int16_t difference,fault_difference;
 int32_t fault_target,fault_actual;
 uint32_t fault_us;
 uint16_t sw,error,wanted_cw,confirmed_cw;
 bool tick_seen,running,have_feedback,seen_lock,ever_enabled,active_seen,trajectory_active;
 bool final_point_pending,final_ack_wait;
 uint32_t final_sync_goal;
} A2_Cycle;
bool A2_CycleInit(A2_Cycle*,uint32_t period_us,uint32_t tick_budget_us);
bool A2_CycleStart(A2_Cycle*,uint32_t now_us,int32_t position);
void A2_CycleTick(A2_Cycle*,uint32_t now_us);
void A2_CycleOnSync(A2_Cycle*); /* One reference for the NEXT SYNC, no catch-up. */
void A2_CycleFeedback(A2_Cycle*,uint32_t now_us,uint16_t sw,uint16_t error,int32_t actual);
void A2_CycleFault(A2_Cycle*,uint32_t mask);
bool A2_CycleLockReady(const A2_Cycle*,uint32_t stable_us);
bool A2_CycleRefreshTarget(A2_Cycle*);
bool A2_CycleEnableHold(A2_Cycle*,uint32_t stable_us);
bool A2_CycleStartTrajectory(A2_Cycle*,const A2_Waypoint*,uint32_t count);
/* Repeat a closed single-period table; no repeated boundary sample or allocation.
 * trajectory_count/index count TOTAL emitted points, not stored table entries. */
bool A2_CycleStartRepeatedTrajectory(A2_Cycle*,const A2_Waypoint*,uint32_t table_count,uint32_t repeats);
bool A2_CycleTrajectoryActive(const A2_Cycle*);
void A2_CycleRequestOff(A2_Cycle*);
void A2_CycleHalt(A2_Cycle*);
#endif
