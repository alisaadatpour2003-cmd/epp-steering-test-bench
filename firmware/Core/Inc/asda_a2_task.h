#ifndef ASDA_A2_TASK_H
#define ASDA_A2_TASK_H

#include <stdint.h>
#include "asda_a2_cycle.h"

/* One-shot commissioning controller for node 1.
 * SYNC-SLOT default: hardware-timed 1 kHz, measured-position HOLD then sine.
 * Capture first failure, confirm OFF, then PRE-OP. One startup fault clear; no runtime restart,
 * EEPROM store, homing, or P1-01 change. */
#ifndef A2_ENABLE_HOLD
#define A2_ENABLE_HOLD 1
#endif
#ifndef A2_CYCLE_US
#define A2_CYCLE_US 1000u
#endif
#ifndef A2_TEST_DURATION_MS
#define A2_TEST_DURATION_MS     300000u /* At least five minutes of active test. */
#endif
/* One conditional attempt per boot; never called by the runtime fault path. */
#ifndef A2_STARTUP_CLEAR_FAULT
#define A2_STARTUP_CLEAR_FAULT 1
#endif
#define A2_STARTUP_OFF_TIMEOUT_MS 1000u
#define A2_STARTUP_CLEAR_TIMEOUT_MS 1000u
#define A2_STARTUP_RESET_PULSE_MS 20u
#define A2_STABLE_LOCK_US       3000000u
#define A2_ACQUIRE_TIMEOUT_US   5000000u
#define A2_HOLD_TIME_US         (A2_TEST_DURATION_MS * 1000u)
#ifndef A2_ENABLE_MOVE_TEST
#define A2_ENABLE_MOVE_TEST     1 /* Requested sine profile, with 1 kHz archival samples. */
#endif
#define A2_MOVE_PREHOLD_US      500000u
#define A2_MOVE_POSTHOLD_US     500000u
#define A2_TICK_BUDGET_US       40u
/* Interval deviation is telemetry, not a stand-alone servo stop. Arbitration
 * and a recovered retransmission can move a successful frame within its slot. */
#define A2_SYNC_BUDGET_US       150u /* interval warning threshold */
/* Request -> SOF guard, measured with the same FDCAN hardware counter.
 * 500 us at 1 kHz leaves half a slot; the existing ACK-before-next-SYNC gate
 * still requires the WHOLE transmission to have completed by the next tick.
 * This is an application budget, not a Delta-specified jitter tolerance. */
#ifndef A2_SYNC_START_LIMIT_US
#define A2_SYNC_START_LIMIT_US  500u
#endif
#if A2_SYNC_START_LIMIT_US == 0u || A2_SYNC_START_LIMIT_US >= A2_CYCLE_US
#error "SYNC start budget must be positive and shorter than one cycle."
#endif
#define A2_MAX_DRIFT_PUU        100000
/* Transient nominal-phase protocol errors are counted, not immediately fatal.
 * Real pending TX must recover within one cycle, capped at 2 ms. PDO feedback follows
 * within the supervisor's existing feedback timeout (100 ms). Repeated errors
 * do not extend an open deadline. No lifetime event-count limit. */
#define A2_LINK_TX_TIMEOUT_US ((A2_CYCLE_US < 2000u) ? A2_CYCLE_US : 2000u)
/* Polling tolerance applies ONLY after real hardware and cyclic confirmations.
 * It never extends the wait for an outstanding frame or the next-SYNC gate. */
#define A2_LINK_TX_POLL_SLACK_US A2_TICK_BUDGET_US

/* Sine commissioning trajectory. 32,000,000 PUU = 1 gearbox OUTPUT revolution.
 * +/-30 degree, 0.1 Hz. Reuse ONE period for at least five minutes.
 * Change only the two user parameters below after the first successful run. */
#define A2_COUNTS_PER_REV          32000000LL
#define A2_SINE_AMPLITUDE_MDEG     30000LL    /* 30000 mdeg = +/-30 degree peak */
#define A2_SINE_PERIOD_MS          10000u     /* 10 s period = 0.1 Hz */
#define A2_SINE_CYCLES             ((A2_TEST_DURATION_MS + A2_SINE_PERIOD_MS - 1u) / A2_SINE_PERIOD_MS)
#define A2_SINE_PERIOD_US          (A2_SINE_PERIOD_MS * 1000u)
#define A2_SINE_STEPS_PER_CYCLE    (A2_SINE_PERIOD_US / A2_CYCLE_US)
#define A2_SINE_POINT_COUNT        (A2_SINE_STEPS_PER_CYCLE * A2_SINE_CYCLES + 1u)
#define A2_SINE_TABLE_POINTS       (A2_SINE_STEPS_PER_CYCLE + 1u)


#if A2_CYCLE_US < 1000u || A2_CYCLE_US > 20000u || (A2_CYCLE_US % 1000u) != 0u
#error "The native 1 ms service requires a 1..20 ms cycle, in whole milliseconds."
#endif
#if A2_TEST_DURATION_MS < 300000u || A2_TEST_DURATION_MS > 3600000u
#error "Test duration must be 300..3600 seconds (bounded modular microsecond timing)."
#endif
#if (A2_SINE_PERIOD_US % A2_CYCLE_US) != 0u
#error "Sine period must contain a whole number of CANopen cycles."
#endif

/* First TX failure, captured before OFF/re-prime changes the state. */
enum {
    A2_TX_ACK_SEQUENCE=1, A2_TX_LEDGER_FULL, A2_TX_CAN_STATUS,
    A2_TX_PDO_DEADLINE, A2_TX_SYNC_ACK_TIMEOUT, A2_TX_PORT_ERROR_HOOK,
    A2_TX_ACK_RETRY_LIMIT, A2_TX_ACK_RETRY_TIMEOUT, /* Reserved old source IDs. */
    A2_TX_LINK_TX_TIMEOUT, A2_TX_LINK_RX_TIMEOUT,
    A2_TX_SYNC_ACK_SEQUENCE, A2_TX_SYNC_LEDGER
};
typedef struct {
    uint32_t source,detail,at_us,hal_error,can_error,psr,ecr,ir,cccr;
    uint32_t txfqs,txefs,rxf0s;
    uint32_t txbrp,txbto,link_pending_mask,link_age_us;
    uint32_t pdo_requests,pdo_confirmed,sync_requests,sync_confirmed;
    uint32_t sync_age_us,sw,cw;
} ASDA_A2_TxFault;

typedef struct {
    uint32_t samples, interval_warnings;
    uint32_t last_start_delay_us, max_start_delay_us;
    uint32_t fault_request, fault_interval_us, fault_start_delay_us;
    uint32_t fault_valid;
} ASDA_A2_SyncTiming;

typedef struct {
    uint32_t observed,ack,crc,other,unknown,recovered,pending,started_us;
    uint32_t tx_pending,tx_started_us,pdo_goal,sync_goal,pending_mask,feedback_goal;
    uint32_t first_flags,first_psr,first_ecr,first_us;
    uint32_t last_psr,last_ecr,last_us;
} ASDA_A2_LinkRecovery;

typedef struct {
    uint32_t running, fault, ticks, max_tick_error_us;
    uint32_t pdo_requests, pdo_confirmed, sync_requests, sync_confirmed;
    uint32_t feedback_count, skipped_sync;
    uint32_t tx_events, sync_interval_min_us, sync_interval_max_us;
    uint32_t max_sync_error_us, setup_error, last_sdo_abort;
    uint16_t sw, error, requested_cw, last_sdo_index;
    int16_t difference;
    uint8_t last_sdo_subindex;
    uint32_t trajectory_active, trajectory_index, trajectory_count;
    int32_t target, actual;
    int32_t fault_target, fault_actual;
    int16_t fault_difference;
    uint32_t fault_us;
    uint32_t heartbeat_count;
    uint16_t last_emcy;
    uint8_t heartbeat_state;
    ASDA_A2_TxFault tx_fault;
    ASDA_A2_LinkRecovery link_recovery;
    ASDA_A2_SyncTiming sync_timing;
} ASDA_A2_Diagnostics;

/* Use as the existing CMSIS-RTOS2 thread entry; replace the old definition. */
void canopen_task(void *argument);

/* Called ONLY by the port's CO_app_STM32_rtBefore hook.
 * main.c calls canopen_app_interrupt() once per TIM7 interrupt.
 * Do not call this function separately from main.c. */
void ASDA_A2_TIM7_1ms(void);

/* Thread-context calls. The stop is latched by the next TIM7 hook and is not
 * an emergency-stop circuit. No API restarts an aborted test automatically. */
void ASDA_A2_RequestStop(void);
void ASDA_A2_GetDiagnostics(ASDA_A2_Diagnostics *out);

#endif
