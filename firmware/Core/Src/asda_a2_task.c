/* CANopenNode-native ASDA-A2 interface B, STM32H743 / FDCAN2 / TIM7 / CMSIS-RTOS2.
 * Revision NATIVE-RTOS 1KHZ PDO-CHECK SD-UDP-TCP RESILIENT-RECORDER UDP-DMA-V2 2026-10-18. Sine motion enabled by default.
 * CANopenNode owns TPDO/RPDO, SYNC producer, NMT, SDO, HB and EMCY.
 * Application reads TX events for verification; it never injects raw frames.
 * All configuration is volatile. One startup fault-clear attempt; no runtime restart, EEPROM store or homing.
 */
#include "asda_a2_task.h"
#include "asda_a2_cycle.h"
#include "asda_a2_profile.h"
#include "asda_a2_pdo.h"
#include "a2_logger.h"
#include "CO_app_STM32.h"
#include "CANopen.h"
#include "301/CO_SDOclient.h"
#include "301/CO_ODinterface.h"
#include "301/CO_PDO.h"
#include "301/CO_HBconsumer.h"
#include "OD.h"
#include "fdcan.h"
#include "tim.h"
#include "cmsis_os2.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>
#include <limits.h>
#include <math.h>

#if !((CO_CONFIG_SDO_CLI) & CO_CONFIG_SDO_CLI_ENABLE)
#error "Enable CO_CONFIG_SDO_CLI_ENABLE in CO_driver_target.h."
#endif

#define A2_DRIVE_NODE       1u
#define A2_MASTER_NODE      10u
#define A2_PDO_ID           (0x200u + A2_DRIVE_NODE) /* RPDO1 = 0x201 for node 1 */
#define A2_FEEDBACK_ID      (0x180u + A2_DRIVE_NODE)
#define A2_EMCY_ID          (0x080u + A2_DRIVE_NODE)
#define A2_HEARTBEAT_ID     (0x700u + A2_DRIVE_NODE)
#define A2_SYNC_ID          0x080u
#define A2_SDO_TIMEOUT_MS   500u

enum {
    SETUP_DWT = 1, SETUP_LAYOUT, SETUP_HAL, SETUP_STACK, SETUP_BITRATE,
    SETUP_OD, SETUP_SDO, SETUP_READBACK, SETUP_INITIAL_STATE, SETUP_TICK,
    SETUP_LOCK, SETUP_ENABLE, SETUP_STOP, SETUP_RESET, SETUP_MOVE, SETUP_DIAG, SETUP_PDO, SETUP_LOG, SETUP_STARTUP_CLEAR=19
};

static CANopenNodeSTM32 node; /* Lifetime must outlive CANopenNode's pointer. */
static A2_Cycle cycle;
static ASDA_A2_TxFault tx_fault;
static ASDA_A2_LinkRecovery link_recovery;
static volatile bool irq_ready;
static volatile bool stop_requested;
static volatile uint32_t hw_generation;
static uint32_t expected_generation;
static volatile uint32_t hw_error, setup_error, last_abort;
static volatile uint16_t last_index;
static volatile uint8_t last_sub;
static uint32_t cycles_per_us, last_cpu_cycles, cpu_remainder, mono_us;
static bool cpu_clock_seen;
static uint32_t tx_event_count, sync_min_us = UINT32_MAX, sync_max_us;
static uint32_t sync_max_error_us;
static uint16_t last_sync_stamp;
static bool have_sync_stamp;
static ASDA_A2_SyncTiming sync_timing;
static uint16_t sync_request_stamps[32], sync_before_stamp;
static bool sync_before_armed;
static bool drive_claimed;
static volatile uint32_t native_rx_updates;
static uint32_t native_rx_seen;
static OD_extension_t feedback_extension;
static bool off_mode, reprime_wait;
static volatile bool foreign_sync_pending;
static uint32_t reprime_goal, native_last_sync_request_us;
static uint16_t expected_cw[32];
static volatile uint8_t heartbeat_state;
static volatile uint16_t last_emcy;
static volatile uint32_t heartbeat_count;
static void native_command(void);
static bool native_prime_off(void);
#if A2_ENABLE_HOLD && A2_ENABLE_MOVE_TEST
static A2_Waypoint sine_points[A2_SINE_TABLE_POINTS];

static int32_t sine_amplitude_puu(void) {
    int32_t amplitude=0;
    (void)A2_SineAmplitude((int32_t)A2_COUNTS_PER_REV,(int32_t)A2_SINE_AMPLITUDE_MDEG,&amplitude);
    return amplitude;
}
static bool build_sine_points(int32_t origin) {
    int32_t amplitude=0;
    return A2_SINE_PERIOD_US%A2_CYCLE_US==0u &&
        A2_SineAmplitude((int32_t)A2_COUNTS_PER_REV,(int32_t)A2_SINE_AMPLITUDE_MDEG,&amplitude) &&
        A2_BuildSine(sine_points,A2_SINE_TABLE_POINTS,origin,amplitude,1u);
}
#endif

static uint32_t irq_lock(void) {
    uint32_t mask = __get_PRIMASK();
    __disable_irq();
    __DMB();
    return mask;
}
static void irq_unlock(uint32_t mask) {
    __DMB();
    __set_PRIMASK(mask);
}
static uint32_t le_value(const uint8_t *p, size_t n) {
    uint32_t v = 0;
    for (size_t i = 0; i < n; ++i) v |= (uint32_t)p[i] << (8u * i);
    return v;
}
static int32_t signed_value(uint32_t raw) {
    int32_t value;
    memcpy(&value, &raw, sizeof(value));
    return value;
}
static uint32_t absolute_delta(uint32_t a, uint32_t b) {
    return a > b ? a - b : b - a;
}
static uint32_t elapsed_us(uint32_t start_cycles) {
    return (uint32_t)(DWT->CYCCNT - start_cycles) / cycles_per_us;
}
static uint32_t clock_us(void) {
    uint32_t mask = irq_lock();
    uint32_t now = mono_us;
    if (cpu_clock_seen) now += (uint32_t)(DWT->CYCCNT - last_cpu_cycles) / cycles_per_us;
    irq_unlock(mask);
    return now;
}

static void native_tx_fault(uint32_t source,uint32_t detail) {
    uint32_t mask=irq_lock();
    /* No printing or blocking in IRQ. Preserve the FIRST failure. */
    if(tx_fault.source==0u && cycle.fault==0u) {
        tx_fault=(ASDA_A2_TxFault){
            .source=source,.detail=detail,.at_us=mono_us,
            .hal_error=hfdcan2.ErrorCode,
            .can_error=node.canOpenStack->CANmodule->CANerrorStatus,
            .psr=hfdcan2.Instance->PSR,.ecr=hfdcan2.Instance->ECR,
            .ir=hfdcan2.Instance->IR,.cccr=hfdcan2.Instance->CCCR,
            .txfqs=hfdcan2.Instance->TXFQS,.txefs=hfdcan2.Instance->TXEFS,
            .rxf0s=hfdcan2.Instance->RXF0S,
            .txbrp=hfdcan2.Instance->TXBRP,.txbto=hfdcan2.Instance->TXBTO,
            .link_pending_mask=link_recovery.pending_mask,
            .link_age_us=link_recovery.observed?(uint32_t)(mono_us-link_recovery.tx_started_us):0u,
            .pdo_requests=cycle.pdo_requests,.pdo_confirmed=cycle.pdo_confirmed,
            .sync_requests=cycle.sync_requests,.sync_confirmed=cycle.sync_confirmed,
            .sync_age_us=(uint32_t)(mono_us-native_last_sync_request_us),
            .sw=cycle.sw,.cw=cycle.wanted_cw
        };
    }
    A2_CycleFault(&cycle,A2_FAULT_TX);
    irq_unlock(mask);
}

/* Error confinement/retransmission belongs to FDCAN. A nominal-phase
 * protocol notification alone does not prove a failed cyclic exchange.
 * PSR is read-to-reset: LEC 0/7 may mean another status read already consumed
 * its type. Retain that ambiguity instead of inventing an ACK/CRC diagnosis.
 * Only the handled sticky HAL PEA bit is cleared; other faults remain fatal. */
static bool native_try_link_recovery(uint32_t flags,uint32_t psr) {
    const uint32_t bad_state=FDCAN_PSR_BO; /* Warning/passive still permit CAN communication. */
    if(flags!=HAL_FDCAN_ERROR_PROTOCOL_ARBT || (psr&bad_state)!=0u ||
       (hfdcan2.Instance->CCCR&FDCAN_CCCR_DAR)!=0u ||
       (node.canOpenStack->CANmodule->CANerrorStatus & ~CO_CAN_ERR_WARN_PASSIVE)!=0u || cycle.fault!=0u)
        return false;
    ++link_recovery.observed;
    uint32_t lec=psr&7u;
    if(lec==3u)++link_recovery.ack;
    else if(lec==6u)++link_recovery.crc;
    else if(lec==0u || lec==7u)++link_recovery.unknown;
    else ++link_recovery.other;
    if(link_recovery.observed==1u) {
        link_recovery.first_flags=flags;link_recovery.first_psr=psr;
        link_recovery.first_ecr=hfdcan2.Instance->ECR;link_recovery.first_us=mono_us;
    }
    link_recovery.last_psr=psr;link_recovery.last_ecr=hfdcan2.Instance->ECR;
    link_recovery.last_us=mono_us;
    if(!link_recovery.pending) {
        link_recovery.pending=1u;link_recovery.started_us=mono_us;
        link_recovery.feedback_goal=cycle.feedback_count;
    }
    /* A second error cannot push back an outstanding TX deadline. A new TX
     * wait can begin while an earlier receive-recovery episode is still open. */
    if(!link_recovery.tx_pending &&
       (cycle.pdo_requests!=cycle.pdo_confirmed || cycle.sync_requests!=cycle.sync_confirmed)) {
        link_recovery.tx_pending=1u;link_recovery.tx_started_us=mono_us;
        link_recovery.pdo_goal=cycle.pdo_requests;
        link_recovery.sync_goal=cycle.sync_requests;
        link_recovery.pending_mask=hfdcan2.Instance->TXBRP;
    }
    hfdcan2.ErrorCode&=~HAL_FDCAN_ERROR_PROTOCOL_ARBT;
    return true;
}

/* Called after reading real TX events, before the next native SYNC. A recovered
 * EPISODE needs successful TX (when pending) AND new valid drive PDO feedback.
 * Observed counts callbacks, not every error flag physically seen on the wire.
 * No synthetic confirmations, raw resends, reset or replacement PDO/SYNC. */
static void native_poll_link_recovery(void) {
    if(!link_recovery.pending)return;
    if(cycle.fault!=0u) {
        link_recovery.pending=0u;link_recovery.tx_pending=0u;return;
    }
    if(link_recovery.tx_pending) {
        uint32_t age=(uint32_t)(mono_us-link_recovery.tx_started_us);
        uint32_t mask=link_recovery.pending_mask;
        bool physical=(hfdcan2.Instance->TXBRP&mask)==0u &&
                      (hfdcan2.Instance->TXBTO&mask)==mask;
        /* At most 32 outstanding confirmations; signed deltas handle wrap. */
        bool cyclic=(int32_t)(cycle.pdo_confirmed-link_recovery.pdo_goal)>=0 &&
                    (int32_t)(cycle.sync_confirmed-link_recovery.sync_goal)>=0;
        /* A 1 ms tick can be observed at 1001 us within its jitter budget.
         * Do not reject an already confirmed transfer solely for that sampling
         * delay. Unconfirmed frames still time out at the ORIGINAL limit.
         * Native PDO/SYNC deadline gates run before the next SYNC as before. */
        if(age<=A2_LINK_TX_TIMEOUT_US+A2_LINK_TX_POLL_SLACK_US && physical && cyclic)
            link_recovery.tx_pending=0u;
        else if(age>=A2_LINK_TX_TIMEOUT_US) {
            link_recovery.pending=0u;link_recovery.tx_pending=0u;
            native_tx_fault(A2_TX_LINK_TX_TIMEOUT,age);return;
        }
    }
    uint32_t age=(uint32_t)(mono_us-link_recovery.started_us);
    if(age>cycle.feedback_timeout_us) {
        link_recovery.pending=0u;link_recovery.tx_pending=0u;
        native_tx_fault(A2_TX_LINK_RX_TIMEOUT,age);return;
    }
    if(!link_recovery.tx_pending && cycle.feedback_count!=link_recovery.feedback_goal) {
        link_recovery.pending=0u;++link_recovery.recovered;return;
    }
    if(age>=cycle.feedback_timeout_us) {
        link_recovery.pending=0u;link_recovery.tx_pending=0u;
        native_tx_fault(A2_TX_LINK_RX_TIMEOUT,age);
    }
}

/* Called by the unmodified CAN driver before Start. All RX remains with
 * CANopenNode's software dispatcher, with no application FIFO ownership. */
static void a2_hw_init(void) {
    irq_ready=false;
    ++hw_generation;
    if(cycle.running) A2_CycleFault(&cycle,A2_FAULT_STACK);
    MX_FDCAN2_Init();
    hw_error=0;
    if(hfdcan2.Init.RxFifo0ElmtsNbr<8u || hfdcan2.Init.TxFifoQueueElmtsNbr<8u ||
       hfdcan2.Init.TxEventsNbr<8u || hfdcan2.Init.TxElmtSize!=FDCAN_DATA_BYTES_8 ||
       hfdcan2.Init.RxFifo0ElmtSize!=FDCAN_DATA_BYTES_8 ||
       hfdcan2.Init.FrameFormat!=FDCAN_FRAME_CLASSIC || hfdcan2.Init.Mode!=FDCAN_MODE_NORMAL) {
        hw_error=SETUP_LAYOUT;return;
    }
    /* Remove legacy filters retained in message RAM from the raw sender. */
    FDCAN_FilterTypeDef f={0};f.IdType=FDCAN_STANDARD_ID;
    f.FilterType=FDCAN_FILTER_MASK;f.FilterConfig=FDCAN_FILTER_DISABLE;
    for(uint32_t i=0;i<hfdcan2.Init.StdFiltersNbr;++i) {
        f.FilterIndex=i;
        if(HAL_FDCAN_ConfigFilter(&hfdcan2,&f)!=HAL_OK) hw_error=SETUP_HAL;
    }
    if(HAL_FDCAN_ConfigTimestampCounter(&hfdcan2,FDCAN_TIMESTAMP_PRESC_1)!=HAL_OK ||
       HAL_FDCAN_EnableTimestampCounter(&hfdcan2,FDCAN_TIMESTAMP_INTERNAL)!=HAL_OK)
        hw_error=SETUP_HAL;
}

static ODR_t feedback_write(OD_stream_t *stream,const void *buf,OD_size_t count,OD_size_t *written) {
    ODR_t result=OD_writeOriginal(stream,buf,count,written);
    if(result==ODR_OK && stream->subIndex==3u && count==4u) ++native_rx_updates;
    return result;
}

/* The port calls this BEFORE CO_CANopenInitPDO(), so RPDO's cached OD_IO uses
 * the extension from its first mapping initialization. */
void CO_app_STM32_ODconfig(CO_t *co) {
    (void)co;
    native_rx_updates=0;native_rx_seen=0;
    memset(&feedback_extension,0,sizeof(feedback_extension));
    feedback_extension.read=OD_readOriginal;feedback_extension.write=feedback_write;
    if(OD_extension_init(OD_ENTRY_H2101,&feedback_extension)!=ODR_OK) hw_error=SETUP_OD;
}
void CO_app_STM32_beforeReset(void) {
    irq_ready=false;
    uint32_t mask=irq_lock();
    if(cycle.running) A2_CycleFault(&cycle,A2_FAULT_STACK);
    irq_unlock(mask);
}
void CO_app_STM32_CANerror(uint32_t flags) {
    uint32_t mask=irq_lock();
    if(cycle.running) {
        if(flags&(FDCAN_IT_RX_FIFO0_MESSAGE_LOST|FDCAN_IT_RX_FIFO1_MESSAGE_LOST))
            A2_CycleFault(&cycle,A2_FAULT_FIFO);
        else {
            uint32_t psr=hfdcan2.Instance->PSR;
            if(!native_try_link_recovery(flags,psr)) {
                bool first=cycle.fault==0u;
                native_tx_fault(A2_TX_PORT_ERROR_HOOK,flags);
                if(first)tx_fault.psr=psr;
            }
        }
    }
    irq_unlock(mask);
}

static bool stack_service(void) {
    if (hw_generation != expected_generation) {
        setup_error = SETUP_RESET;
        return false;
    }
    canopen_app_process();
    if (hw_generation != expected_generation) {
        setup_error = SETUP_RESET;
        return false;
    }
    return true;
}

/* Capture BEFORE the repository port calls its native CO_process_SYNC().
 * No synthetic SYNC or retry: the stack/hardware still own transmission.
 * Recompute due here because OFF re-prime may have changed 1006 above. */
static void sync_timing_prepare(void) {
    CO_SYNC_t *sync=node.canOpenStack->SYNC;
    uint32_t period=OD_PERSIST_COMM.x1006_communicationCyclePeriod;
    sync_before_armed=period!=0u && sync->isProducer && sync->timer+1000u>=period;
    if(sync_before_armed)sync_before_stamp=HAL_FDCAN_GetTimestampCounter(&hfdcan2);
}

/* Called after native producer SYNC, before incrementing its request count.
 * A hardware TX event is matched to this request, not to an arbitrary previous
 * frame. Both callbacks execute under the repository port's OD/IRQ lock. */
static void sync_timing_requested(void) {
    uint32_t pending=cycle.sync_requests-cycle.sync_confirmed;
    if(!sync_before_armed || pending>=32u)
        native_tx_fault(A2_TX_SYNC_LEDGER,pending);
    else sync_request_stamps[cycle.sync_requests%32u]=sync_before_stamp;
    sync_before_armed=false;
}

/* Tx event exists only after successful transmission; its TXTS is the frame's
 * SOF timestamp (RM0433), NOT its completion time. ACK-before-next-SYNC remains
 * a separate gate. Raw interval jitter alone does not prove a missed slot. */
static void sync_timing_event(uint16_t stamp,uint16_t requested,uint32_t sequence) {
    uint32_t interval=0;
    if(have_sync_stamp) {
        interval=(uint16_t)(stamp-last_sync_stamp);
        uint32_t error=absolute_delta(interval,A2_CYCLE_US);
        if(interval<sync_min_us)sync_min_us=interval;
        if(interval>sync_max_us)sync_max_us=interval;
        if(error>sync_max_error_us)sync_max_error_us=error;
        if(error>A2_SYNC_BUDGET_US)++sync_timing.interval_warnings;
    }
    have_sync_stamp=true;last_sync_stamp=stamp;
    uint32_t delay=(uint16_t)(stamp-requested);
    ++sync_timing.samples;sync_timing.last_start_delay_us=delay;
    if(delay>sync_timing.max_start_delay_us)sync_timing.max_start_delay_us=delay;
    if(delay>A2_SYNC_START_LIMIT_US && cycle.fault==0u) {
        sync_timing.fault_valid=1u;sync_timing.fault_request=sequence;
        sync_timing.fault_interval_us=interval;sync_timing.fault_start_delay_us=delay;
        A2_CycleFault(&cycle,A2_FAULT_WIRE_TIME);
    }
}

static void read_tx_events(void) {
    if ((hfdcan2.Instance->IR & FDCAN_FLAG_TX_EVT_FIFO_ELT_LOST) != 0u) {
        __HAL_FDCAN_CLEAR_FLAG(&hfdcan2, FDCAN_FLAG_TX_EVT_FIFO_ELT_LOST);
        if (cycle.running) A2_CycleFault(&cycle, A2_FAULT_FIFO);
    }
    for (unsigned i = 0; i < 8u && (hfdcan2.Instance->TXEFS & FDCAN_TXEFS_EFFL) != 0u; ++i) {
        FDCAN_TxEventFifoTypeDef event;
        if (HAL_FDCAN_GetTxEvent(&hfdcan2, &event) != HAL_OK) {
            if (cycle.running) A2_CycleFault(&cycle, A2_FAULT_FIFO);
            return;
        }
        if(event.Identifier==A2_PDO_ID && cycle.running) {
            uint32_t pending=cycle.pdo_requests-cycle.pdo_confirmed;
            if(pending==0u || pending>32u) native_tx_fault(A2_TX_ACK_SEQUENCE,pending);
            else {cycle.confirmed_cw=expected_cw[cycle.pdo_confirmed%32u];++cycle.pdo_confirmed;}
        }
        if(event.Identifier==A2_SYNC_ID && cycle.running) {
            uint32_t pending=cycle.sync_requests-cycle.sync_confirmed;
            if(pending==0u || pending>32u)native_tx_fault(A2_TX_SYNC_ACK_SEQUENCE,pending);
            else {
                uint16_t requested=sync_request_stamps[cycle.sync_confirmed%32u];
                ++cycle.sync_confirmed;
                sync_timing_event((uint16_t)event.TxTimestamp,requested,cycle.sync_confirmed);
            }
        }
        ++tx_event_count;
    }
}

static bool native_period(uint32_t us) {
    return OD_set_u32(OD_ENTRY_H1006,0,us,false)==ODR_OK;
}
static bool native_type(uint8_t type) {
    return OD_set_u8(OD_ENTRY_H1800,2,type,false)==ODR_OK;
}
static bool native_schedule(void) {
    if(cycle.pdo_requests-cycle.pdo_confirmed>=32u) {
        native_tx_fault(A2_TX_LEDGER_FULL,cycle.pdo_requests-cycle.pdo_confirmed);return false;
    }
    expected_cw[cycle.pdo_requests%32u]=OD_RAM.x2100_a2Command.controlword;
    ++cycle.pdo_requests;
    return true;
}
static void native_command(void) {
    uint32_t q=(uint32_t)cycle.target;
    OD_RAM.x2100_a2Command.positionLow=(uint16_t)q;
    OD_RAM.x2100_a2Command.positionHigh=(uint16_t)(q>>16);
    OD_RAM.x2100_a2Command.difference=cycle.fault?0:cycle.difference;
    OD_RAM.x2100_a2Command.controlword=cycle.fault?0:cycle.wanted_cw;
}
static bool native_prime_off(void) {
    if(!native_period(0) || !native_type(254))return false;
    native_command();OD_RAM.x2100_a2Command.controlword=0;
    if(!native_schedule())return false;
    CO_TPDOsendRequest(&node.canOpenStack->TPDO[0]);
    reprime_goal=cycle.pdo_requests;reprime_wait=true;
    return true;
}

/* Runs inside the repository port's OD lock, immediately BEFORE its normal
 * CO_process_SYNC/RPDO/TPDO calls. No RTOS calls or busy waits. */
void ASDA_A2_TIM7_1ms(void) {
    if(!irq_ready)return;
    uint32_t cpu=DWT->CYCCNT;
    if(!cpu_clock_seen){last_cpu_cycles=cpu;cpu_clock_seen=true;}
    else {
        uint32_t dt=(uint32_t)(cpu-last_cpu_cycles)+cpu_remainder;
        last_cpu_cycles=cpu;mono_us+=dt/cycles_per_us;cpu_remainder=dt%cycles_per_us;
    }
    read_tx_events();
    A2_CycleTick(&cycle,mono_us);
    native_poll_link_recovery();
    if(!cycle.running)return;
    CO_t *co=node.canOpenStack;
    if(stop_requested)A2_CycleFault(&cycle,A2_FAULT_REQUEST);
    if((hfdcan2.Instance->PSR&FDCAN_PSR_BO)!=0u ||
       (co->CANmodule->CANerrorStatus & ~CO_CAN_ERR_WARN_PASSIVE)!=0u)
        native_tx_fault(A2_TX_CAN_STATUS,co->CANmodule->CANerrorStatus);
    if(CO_NMT_getInternalState(co->NMT)!=CO_NMT_OPERATIONAL) {
        A2_CycleFault(&cycle,A2_FAULT_STATE);(void)native_period(0);return;
    }
    bool due=OD_PERSIST_COMM.x1006_communicationCyclePeriod!=0u &&
        co->SYNC->timer+1000u>=OD_PERSIST_COMM.x1006_communicationCyclePeriod;
    /* At 1 kHz a previous unconfirmed SYNC must not leak into the next cycle. */
    if(due && cycle.sync_requests!=cycle.sync_confirmed) {
        ++cycle.skipped_sync;
        native_tx_fault(A2_TX_SYNC_ACK_TIMEOUT,(uint32_t)(mono_us-native_last_sync_request_us));
        if(!reprime_wait && !native_prime_off())A2_CycleFault(&cycle,A2_FAULT_STACK);
    }
    if(due && cycle.pdo_confirmed!=cycle.pdo_requests) {
        ++cycle.skipped_sync;
        native_tx_fault(A2_TX_PDO_DEADLINE,cycle.pdo_requests-cycle.pdo_confirmed);
        if(!reprime_wait && !native_prime_off())A2_CycleFault(&cycle,A2_FAULT_STACK);
    }
    if(cycle.fault && !off_mode) {
        off_mode=true;A2_CycleRequestOff(&cycle);
        if(!reprime_wait && !native_prime_off())A2_CycleFault(&cycle,A2_FAULT_STACK);
    }
    if(reprime_wait && cycle.pdo_confirmed>=reprime_goal) {
        reprime_wait=false;
        if(!native_type(1) || !native_period(A2_CYCLE_US))A2_CycleFault(&cycle,A2_FAULT_STACK);
        native_last_sync_request_us=mono_us;
    }
    if(OD_PERSIST_COMM.x1006_communicationCyclePeriod &&
       cycle.sync_requests!=cycle.sync_confirmed &&
       (uint32_t)(mono_us-native_last_sync_request_us)>=A2_LINK_TX_TIMEOUT_US) {
        native_tx_fault(A2_TX_SYNC_ACK_TIMEOUT,(uint32_t)(mono_us-native_last_sync_request_us));
        if(!reprime_wait && !native_prime_off())A2_CycleFault(&cycle,A2_FAULT_STACK);
    }
    sync_timing_prepare();
}
void CO_app_STM32_rtBefore(uint32_t dt) {
    (void)dt;ASDA_A2_TIM7_1ms();
}
/* Runs AFTER native RPDO writes and BEFORE native TPDO transmission. */
void CO_app_STM32_rtAfterRPDO(uint32_t dt,bool_t syncWas) {
    (void)dt;
    if(!irq_ready || !cycle.running)return;
    if(native_rx_seen!=native_rx_updates) {
        native_rx_seen=native_rx_updates;
        A2_CycleFeedback(&cycle,mono_us,OD_RAM.x2101_a2Feedback.statusword,
            OD_RAM.x2101_a2Feedback.errorcode,OD_RAM.x2101_a2Feedback.actualPosition);
    }
    if(foreign_sync_pending) {
        /* A received SYNC is never counted as our acknowledged transmission.
         * Also replace the next native TPDO payload with OFF immediately. */
        foreign_sync_pending=false;native_command();return;
    }
    if(syncWas) {
        sync_timing_requested();
        native_last_sync_request_us=mono_us;
        A2_CycleOnSync(&cycle);
        native_command();
        /* Storage/network are observers. Their failure never changes CW or trajectory. */
        (void)A2_LoggerCapture(mono_us,cycle.target,cycle.actual,cycle.sw,cycle.error,
            cycle.wanted_cw,cycle.trajectory_active,cycle.fault,link_recovery.observed,cycle.feedback_count);
        if(CO_NMT_getInternalState(node.canOpenStack->NMT)==CO_NMT_OPERATIONAL &&
           node.canOpenStack->TPDO[0].transmissionType==1u)
            (void)native_schedule();
    }
}

static void foreign_sync(void *object) {
    (void)object;uint32_t mask=irq_lock();
    if(cycle.running) {
        foreign_sync_pending=true;A2_CycleFault(&cycle,A2_FAULT_OTHER_SYNC);
    }
    irq_unlock(mask);
}
static void emcy_received(uint16_t ident,uint16_t code,uint8_t reg,uint8_t bit,uint32_t info) {
    (void)reg;(void)bit;(void)info;
    if(ident!=A2_EMCY_ID)return;
    last_emcy=code;
    uint32_t mask=irq_lock();
    if(code && cycle.running)A2_CycleFault(&cycle,A2_FAULT_DRIVE);
    irq_unlock(mask);
}
static void hb_changed(uint8_t id,uint8_t idx,CO_NMT_internalState_t state,void *object) {
    (void)idx;(void)object;if(id!=A2_DRIVE_NODE)return;
    heartbeat_state=(uint8_t)state;++heartbeat_count;
    uint32_t mask=irq_lock();
    if(cycle.running && state!=CO_NMT_OPERATIONAL)A2_CycleFault(&cycle,A2_FAULT_HEARTBEAT);
    irq_unlock(mask);
}
static void hb_lost(uint8_t id,uint8_t idx,void *object) {
    (void)idx;(void)object;if(id!=A2_DRIVE_NODE)return;
    uint32_t mask=irq_lock();
    if(cycle.running)A2_CycleFault(&cycle,A2_FAULT_HEARTBEAT);
    irq_unlock(mask);
}

void ASDA_A2_RequestStop(void) {
    stop_requested = true;
}

void ASDA_A2_GetDiagnostics(ASDA_A2_Diagnostics *out) {
    if (out == NULL) return;
    uint32_t mask = irq_lock();
    *out = (ASDA_A2_Diagnostics){
        .running=cycle.running, .fault=cycle.fault, .ticks=cycle.ticks,
        .max_tick_error_us=cycle.max_tick_error_us,
        .pdo_requests=cycle.pdo_requests, .pdo_confirmed=cycle.pdo_confirmed,
        .sync_requests=cycle.sync_requests, .sync_confirmed=cycle.sync_confirmed,
        .feedback_count=cycle.feedback_count, .skipped_sync=cycle.skipped_sync,
        .tx_events=tx_event_count,
        .sync_interval_min_us=sync_min_us==UINT32_MAX ? 0u : sync_min_us,
        .sync_interval_max_us=sync_max_us, .max_sync_error_us=sync_max_error_us,
        .setup_error=setup_error, .last_sdo_abort=last_abort,
        .sw=cycle.sw, .error=cycle.error, .requested_cw=cycle.wanted_cw,
        .difference=cycle.difference,
        .last_sdo_index=last_index, .last_sdo_subindex=last_sub,
        .trajectory_active=cycle.trajectory_active ? 1u : 0u,
        .trajectory_index=cycle.trajectory_index, .trajectory_count=cycle.trajectory_count,
        .target=cycle.target, .actual=cycle.actual,
        .fault_target=cycle.fault_target,.fault_actual=cycle.fault_actual,
        .fault_difference=cycle.fault_difference,.fault_us=cycle.fault_us,
        .heartbeat_state=heartbeat_state,.heartbeat_count=heartbeat_count,.last_emcy=last_emcy,
        .tx_fault=tx_fault,.link_recovery=link_recovery,.sync_timing=sync_timing
    };
    irq_unlock(mask);
}

static int sdo_exchange(uint16_t index, uint8_t sub, uint32_t *value,
                         uint8_t width, bool write) {
    if (hw_generation != expected_generation || node.canOpenStack == NULL) {
        setup_error=SETUP_RESET;
        return -3;
    }
    CO_SDOclient_t *client = node.canOpenStack->SDOclient;
    CO_SDO_abortCode_t abort = CO_SDO_AB_NONE;
    CO_SDO_return_t ret;
    uint8_t data[4] = {0};
    size_t size = 0;
    uint32_t start = DWT->CYCCNT, previous = start;
    uint32_t generation = hw_generation;
    last_index=index; last_sub=sub; last_abort=0;
    if (client == NULL || width == 0u || width > 4u) return -1;
    ret=CO_SDOclient_setup(client,0x600u+A2_DRIVE_NODE,0x580u+A2_DRIVE_NODE,A2_DRIVE_NODE);
    if (ret != CO_SDO_RT_ok_communicationEnd) return -2;
    if (write) {
        for (unsigned i=0;i<width;++i) data[i]=(uint8_t)(*value>>(8u*i));
        ret=CO_SDOclientDownloadInitiate(client,index,sub,width,A2_SDO_TIMEOUT_MS,false);
        if (ret != CO_SDO_RT_ok_communicationEnd) goto failed;
        if (CO_SDOclientDownloadBufWrite(client,data,width) != width) goto failed;
    } else {
        ret=CO_SDOclientUploadInitiate(client,index,sub,A2_SDO_TIMEOUT_MS,false);
        if (ret != CO_SDO_RT_ok_communicationEnd) goto failed;
    }
    for (;;) {
        /* A reset may replace/free the SDO client: never touch the old pointer. */
        if (!stack_service() || hw_generation != generation) return -3;
        uint32_t cpu=DWT->CYCCNT;
        uint32_t dt=(uint32_t)(cpu-previous)/cycles_per_us;
        previous=cpu;
        if (write) ret=CO_SDOclientDownload(client,dt,false,false,&abort,NULL,NULL);
        else ret=CO_SDOclientUpload(client,dt,false,&abort,NULL,&size,NULL);
        if (ret < 0) goto failed;
        if (ret == CO_SDO_RT_ok_communicationEnd) break;
        if (elapsed_us(start) > (A2_SDO_TIMEOUT_MS+100u)*1000u) goto failed;
        osDelay(1); /* SDO processing only, never schedules cyclic frames. */
    }
    if (!write) {
        size_t got=CO_SDOclientUploadBufRead(client,data,sizeof(data));
        if (got != width || size != width) goto failed;
        *value=le_value(data,width);
    }
    CO_SDOclientClose(client);
    return 0;
failed:
    last_abort=(uint32_t)abort;
    CO_SDOclientClose(client);
    printf("A2 SDO failed %04X:%02X, abort=%08lX\r\n",index,sub,(unsigned long)last_abort);
    return -4;
}
static bool read_value(uint16_t index,uint8_t sub,uint8_t width,uint32_t *value) {
    if (sdo_exchange(index,sub,value,width,false) == 0) return true;
    if (setup_error!=SETUP_RESET) setup_error=SETUP_SDO;
    return false;
}
static bool expect_value(uint16_t index,uint8_t sub,uint8_t width,uint32_t expected) {
    uint32_t value=0;
    if (!read_value(index,sub,width,&value)) return false;
    if (value == expected) return true;
    setup_error=SETUP_READBACK;
    printf("A2 mismatch %04X:%02X expected=%08lX got=%08lX\r\n",index,sub,
           (unsigned long)expected,(unsigned long)value);
    return false;
}
static bool write_verify(uint16_t index,uint8_t sub,uint8_t width,uint32_t value) {
    uint32_t sent=value;
    if (sdo_exchange(index,sub,&sent,width,true) != 0) {
        if (setup_error!=SETUP_RESET) setup_error=SETUP_SDO;
        return false;
    }
    if (!expect_value(index,sub,width,value)) return false;
    printf("ACK/readback %04X:%02X = %08lX\r\n",index,sub,(unsigned long)value);
    return true;
}

static bool wait_ms(uint32_t duration) {
    uint32_t start=DWT->CYCCNT;
    while (elapsed_us(start) < duration*1000u) {
        if (!stack_service()) return false;
        osDelay(1);
    }
    return true;
}

static bool send_nmt(uint8_t command) {
    uint32_t mask=irq_lock();
    CO_ReturnError_t ret=CO_NMT_sendCommand(node.canOpenStack->NMT,(CO_NMT_command_t)command,A2_DRIVE_NODE);
    irq_unlock(mask);
    return ret==CO_ERROR_NO;
}

static void fault_detail(void) {
    /* Supplemental reads must not hide the SDO/configuration failure which
     * originally stopped the task. */
    uint32_t saved_error=setup_error, saved_abort=last_abort;
    uint16_t saved_index=last_index;
    uint8_t saved_sub=last_sub;
    uint32_t raw=0;
    if (read_value(0x2001,0,2,&raw))
        printf("P0-01 raw=%04lX\r\n",(unsigned long)raw);
    if (read_value(0x1003,0,1,&raw) && raw != 0u && read_value(0x1003,1,4,&raw))
        printf("1003:01=%08lX CANopen=%04lX Delta alarm=AL%03lX\r\n",
            (unsigned long)raw,(unsigned long)(raw&0xFFFFu),(unsigned long)(raw>>16));
    setup_error=saved_error; last_abort=saved_abort;
    last_index=saved_index; last_sub=saved_sub;
}

static void print_diagnostics(const char *stage) {
    A2_LoggerPrintStatus();
    ASDA_A2_Diagnostics d;
    ASDA_A2_GetDiagnostics(&d);
    if(d.feedback_count==0u)
        printf("[%s] CYCLIC FEEDBACK UNAVAILABLE: SW/Err/Actual are not sampled; "
               "see initial SDO readings. PDOack=%lu SYNCack=%lu RX=0.\r\n",
               stage,(unsigned long)d.pdo_confirmed,(unsigned long)d.sync_confirmed);
    else printf("[%s] SW=%04X Err=%04X CW=%04X Target=%ld Actual=%ld Diff=%d "
           "Traj=%lu Fault=%08lX TickErr=%lu us SYNC=%lu..%lu us "
           "PDOack=%lu SYNCack=%lu RX=%lu Skip=%lu\r\n",
           stage,d.sw,d.error,d.requested_cw,(long)d.target,(long)d.actual,
           (int)d.difference,(unsigned long)d.trajectory_active,
           (unsigned long)d.fault,(unsigned long)d.max_tick_error_us,
           (unsigned long)d.sync_interval_min_us,(unsigned long)d.sync_interval_max_us,
           (unsigned long)d.pdo_confirmed,(unsigned long)d.sync_confirmed,
           (unsigned long)d.feedback_count,(unsigned long)d.skipped_sync);
    printf("  native OD RX=2101 TPDO=201 SYNC=80 HB=%u/%lu EMCY=%04X\r\n",
           (unsigned)d.heartbeat_state,(unsigned long)d.heartbeat_count,d.last_emcy);
    printf("  LINK: events=%lu ACK=%lu CRC=%lu other=%lu unknown=%lu recovered=%lu pending=%lu TXwait=%lu\r\n",
        (unsigned long)d.link_recovery.observed,(unsigned long)d.link_recovery.ack,
        (unsigned long)d.link_recovery.crc,(unsigned long)d.link_recovery.other,
        (unsigned long)d.link_recovery.unknown,(unsigned long)d.link_recovery.recovered,
        (unsigned long)d.link_recovery.pending,(unsigned long)d.link_recovery.tx_pending);
    printf("  SYNC SLOT: samples=%lu jitter-warn=%lu start-delay=%lu max=%lu limit=%lu us\r\n",
        (unsigned long)d.sync_timing.samples,(unsigned long)d.sync_timing.interval_warnings,
        (unsigned long)d.sync_timing.last_start_delay_us,(unsigned long)d.sync_timing.max_start_delay_us,
        (unsigned long)A2_SYNC_START_LIMIT_US);
    if(d.sync_timing.fault_valid)
        printf("SYNC SLOT STOP: request=%lu interval=%lu us request-to-SOF=%lu us limit=%lu us\r\n",
            (unsigned long)d.sync_timing.fault_request,(unsigned long)d.sync_timing.fault_interval_us,
            (unsigned long)d.sync_timing.fault_start_delay_us,(unsigned long)A2_SYNC_START_LIMIT_US);
}

static bool cycle_faulted(void) {
    uint32_t mask=irq_lock();
    if (cycle.running && cycle.wanted_cw!=0u &&
        (!cycle.have_feedback ||
         (uint32_t)(cycle.now_us-cycle.feedback_us)>=cycle.feedback_timeout_us))
        A2_CycleFault(&cycle,A2_FAULT_RX_TIMEOUT);
    bool faulted=cycle.fault!=0u;
    irq_unlock(mask);
    return faulted;
}

static const char *tx_source_name(uint32_t source) {
    switch(source) {
        case A2_TX_ACK_SEQUENCE:return "ACK_SEQUENCE";
        case A2_TX_LEDGER_FULL:return "LEDGER_FULL";
        case A2_TX_CAN_STATUS:return "CAN_STATUS";
        case A2_TX_PDO_DEADLINE:return "PDO_DEADLINE";
        case A2_TX_SYNC_ACK_TIMEOUT:return "SYNC_ACK_TIMEOUT";
        case A2_TX_PORT_ERROR_HOOK:return "PORT_ERROR_HOOK";
        case A2_TX_ACK_RETRY_LIMIT:return "ACK_RETRY_LIMIT";
        case A2_TX_ACK_RETRY_TIMEOUT:return "ACK_RETRY_TIMEOUT";
        case A2_TX_LINK_TX_TIMEOUT:return "LINK_TX_TIMEOUT";
        case A2_TX_LINK_RX_TIMEOUT:return "LINK_RX_TIMEOUT";
        case A2_TX_SYNC_ACK_SEQUENCE:return "SYNC_ACK_SEQUENCE";
        case A2_TX_SYNC_LEDGER:return "SYNC_LEDGER";
        default:return "NONE";
    }
}
static void print_tx_cause(const ASDA_A2_Diagnostics *d) {
    const ASDA_A2_TxFault *t=&d->tx_fault;
    if(t->source==0u)return;
    printf("LINK STOP CAUSE: source=%s(%lu) detail=%08lX time=%lu us SW=%04lX CW=%04lX\r\n",
        tx_source_name(t->source),(unsigned long)t->source,(unsigned long)t->detail,
        (unsigned long)t->at_us,(unsigned long)t->sw,(unsigned long)t->cw);
    printf("TX HW: HAL=%08lX CO=%04lX PSR=%08lX ECR=%08lX IR=%08lX CCCR=%08lX\r\n",
        (unsigned long)t->hal_error,(unsigned long)t->can_error,(unsigned long)t->psr,
        (unsigned long)t->ecr,(unsigned long)t->ir,(unsigned long)t->cccr);
    printf("TX FIFO: TXFQS=%08lX TXEFS=%08lX RXF0S=%08lX\r\n",
        (unsigned long)t->txfqs,(unsigned long)t->txefs,(unsigned long)t->rxf0s);
    printf("TX COUNTERS: PDO=%lu/%lu SYNC=%lu/%lu syncAge=%lu us\r\n",
        (unsigned long)t->pdo_confirmed,(unsigned long)t->pdo_requests,
        (unsigned long)t->sync_confirmed,(unsigned long)t->sync_requests,
        (unsigned long)t->sync_age_us);
    if(t->source==A2_TX_LINK_TX_TIMEOUT)
        printf("LINK TX FENCE: mask=%08lX TXBRP=%08lX TXBTO=%08lX age=%lu us "
               "limit=%lu us confirmed-poll-slack=%lu us\r\n",
               (unsigned long)t->link_pending_mask,(unsigned long)t->txbrp,
               (unsigned long)t->txbto,(unsigned long)t->link_age_us,
               (unsigned long)A2_LINK_TX_TIMEOUT_US,(unsigned long)A2_LINK_TX_POLL_SLACK_US);
    printf("CAN DECODE: LEC=%lu DLEC=%lu TEC=%lu REC=%lu BO=%lu EW=%lu EP=%lu\r\n",
        (unsigned long)(t->psr&7u),(unsigned long)((t->psr>>8)&7u),
        (unsigned long)(t->ecr&255u),(unsigned long)((t->ecr>>8)&127u),
        (unsigned long)((t->psr>>7)&1u),(unsigned long)((t->psr>>6)&1u),
        (unsigned long)((t->psr>>5)&1u));
}

static bool pdo_read(void *context,uint16_t i,uint8_t sub,uint8_t width,uint32_t *v) {
    (void)context;return read_value(i,sub,width,v);
}
static bool pdo_write(void *context,uint16_t i,uint8_t sub,uint8_t width,uint32_t v) {
    (void)context;
    if(sdo_exchange(i,sub,&v,width,true)==0)return true;
    if(setup_error!=SETUP_RESET)setup_error=SETUP_SDO;
    return false;
}
static void pdo_mismatch(void *context,uint16_t i,uint8_t sub,uint32_t expected,uint32_t actual) {
    (void)context;
    printf("PDO DIFF %04X:%02X actual=%08lX required=%08lX\r\n",i,sub,
        (unsigned long)actual,(unsigned long)expected);
}
static bool configure_drive(void) {
    if (!send_nmt(0x80) || !wait_ms(30)) {
        if (setup_error==0u) setup_error=SETUP_HAL;
        return false;
    }
    if(!write_verify(0x6040,0,2,0))return false;
    uint32_t sw=0,err=0;
    if(cycle.running || !read_value(0x6041,0,2,&sw) || !read_value(0x603F,0,2,&err))return false;
    if((sw&0x000Cu)!=0u || err!=0u) {
        setup_error=SETUP_INITIAL_STATE;return false;
    }
    /* Common volatile settings are independent of the verified PDO profile. */
    static const struct {uint16_t index;uint8_t sub,width;uint32_t value;} writes[]={
        {0x1017,0,2,100u},
        {0x60C0,0,2,0xFFFEu},
        {0x60C2,1,1,A2_CYCLE_US/1000u},{0x60C2,2,1,0xFDu},
        {0x1005,0,4,0x80u},{0x1006,0,4,A2_CYCLE_US},{0x6060,0,1,7}
    };
    for(size_t i=0;i<sizeof(writes)/sizeof(writes[0]);++i)
        if(!write_verify(writes[i].index,writes[i].sub,writes[i].width,writes[i].value))return false;

    uint32_t start=DWT->CYCCNT, mode=0;
    do {
        if(!read_value(0x6061,0,1,&mode))return false;
        if(mode==7u)break;
        if(!wait_ms(5))return false;
    } while(elapsed_us(start)<500000u);
    if(mode!=7u) {setup_error=SETUP_READBACK;return false;}
    /* Audit AFTER mode/period setup, so subsequent configuration writes cannot
     * invalidate the verified PDO profile before NMT start. */
    printf("PDO CHECK: Servo OFF verified; PRE-OP requested. Auditing drive profile.\r\n");
    const A2_PdoIo io={.read=pdo_read,.write=pdo_write,.mismatch=pdo_mismatch};
    A2_PdoAudit audit;
    if(!A2_PdoEnsure(&io,A2_DRIVE_NODE,true,&audit)) {
        if(setup_error==0u)setup_error=SETUP_PDO;
        printf("PDO CHECK FAILED at %04X:%02X; no enable.\r\n",audit.failed_index,audit.failed_sub);
        return false;
    }
    printf("PDO CHECK PASS: mismatches=%lu repaired-PDOs=%lu SDO-reads=%lu writes=%lu.\r\n",
        (unsigned long)audit.mismatches,(unsigned long)audit.repaired,
        (unsigned long)audit.reads,(unsigned long)audit.writes);
    return true;
}

/* RM0433 table 57: APB1 timer input depends on D2PPRE1 AND TIMPRE.
 * Verify the actual running registers; do not assume the RTOS tick sets 1 kHz. */
static bool nominal_timer_ok(void) {
    static const uint8_t multiplier[2][8]={{1,1,1,1,2,2,2,2},{1,1,1,1,2,4,4,4}};
    uint32_t ppre=(RCC->D2CFGR&RCC_D2CFGR_D2PPRE1)>>RCC_D2CFGR_D2PPRE1_Pos;
    uint32_t timpre=(RCC->CFGR&RCC_CFGR_TIMPRE)!=0u;
    uint32_t input=HAL_RCC_GetPCLK1Freq()*multiplier[timpre][ppre];
    uint32_t psc=htim7.Instance->PSC, arr=htim7.Instance->ARR;
    uint64_t divider=((uint64_t)psc+1u)*((uint64_t)arr+1u);
    uint32_t rate=divider!=0u?(uint32_t)(input/divider):0u;
    printf("TIM7 HW: input=%lu Hz PSC=%lu ARR=%lu rate=%lu Hz; one control/sample slot=1000 us.\r\n",
        (unsigned long)input,(unsigned long)psc,(unsigned long)arr,(unsigned long)rate);
    return input!=0u && divider!=0u && input%divider==0u && rate==1000u &&
           (htim7.Instance->CR1&TIM_CR1_CEN)!=0u && (htim7.Instance->DIER&TIM_DIER_UIE)!=0u;
}

static bool nominal_bitrate_ok(void) {
    uint32_t kernel=HAL_RCCEx_GetPeriphCLKFreq(RCC_PERIPHCLK_FDCAN);
    uint32_t nbtp=hfdcan2.Instance->NBTP;
    uint32_t prescaler=((nbtp & FDCAN_NBTP_NBRP)>>FDCAN_NBTP_NBRP_Pos)+1u;
    uint32_t seg1=((nbtp & FDCAN_NBTP_NTSEG1)>>FDCAN_NBTP_NTSEG1_Pos)+1u;
    uint32_t seg2=((nbtp & FDCAN_NBTP_NTSEG2)>>FDCAN_NBTP_NTSEG2_Pos)+1u;
    uint32_t divider=(FDCAN_CCU->CCFG & FDCANCCU_CCFG_CDIV)>>FDCANCCU_CCFG_CDIV_Pos;
    divider=divider==0u ? 1u : 2u*divider;
    uint32_t denominator=divider*prescaler*(1u+seg1+seg2);
    printf("FDCAN kernel=%lu Hz, divider=%lu, NBRP=%lu, NTSEG1=%lu, NTSEG2=%lu\r\n",
        (unsigned long)kernel,(unsigned long)divider,(unsigned long)prescaler,
        (unsigned long)seg1,(unsigned long)seg2);
    return kernel != 0u && kernel/denominator == 1000000u && kernel%denominator == 0u;
}

/* Called once by canopen_task, before configuration, NMT start or cyclic TX.
 * The caller validates P1-01/interface first. Runtime faults never call here. */
static bool startup_prepare_drive(void) {
    if(cycle.running) {
        setup_error=SETUP_STARTUP_CLEAR;
        printf("STARTUP RESET refused during active cyclic control.\r\n");return false;
    }
    uint32_t sw=0,error=0,start=0;
    bool reported=false;
    if(!read_value(0x6041,0,2,&sw) || !read_value(0x603F,0,2,&error))return false;
    printf("STARTUP CHECK: SW=%04lX Err=%04lX.\r\n",(unsigned long)sw,(unsigned long)error);
    if((sw&0x0008u)!=0u || error!=0u) {
        printf("STARTUP FAULT BEFORE CLEAR: SW=%04lX Err=%04lX; reading alarm/history.\r\n",
               (unsigned long)sw,(unsigned long)error);
        fault_detail();reported=true;
    }
    /* A MCU reset can leave the remote drive enabled. Request OFF by SDO
     * before changing NMT state, and positively check operation-enabled=0. */
    if((sw&0x000Cu)!=0u || error!=0u) {
        if(!write_verify(0x6040,0,2,0))return false;
        start=HAL_GetTick();
        for(;;) {
            if(!read_value(0x6041,0,2,&sw) || !read_value(0x603F,0,2,&error))return false;
            if((sw&0x0004u)==0u)break;
            if((uint32_t)(HAL_GetTick()-start)>=A2_STARTUP_OFF_TIMEOUT_MS) {
                setup_error=SETUP_STARTUP_CLEAR;
                printf("STARTUP OFF NOT CONFIRMED: no fault reset or enable.\r\n");return false;
            }
            if(!wait_ms(10))return false;
        }
        if(!send_nmt(0x80) || !wait_ms(20)) {
            if(setup_error==0u)setup_error=SETUP_STARTUP_CLEAR;
            return false;
        }
        if(!read_value(0x6041,0,2,&sw) || !read_value(0x603F,0,2,&error))return false;
        if((sw&0x0004u)!=0u) {
            setup_error=SETUP_STARTUP_CLEAR;
            printf("STARTUP OFF lost before reset; no enable.\r\n");return false;
        }
    }
    if((sw&0x0008u)!=0u || error!=0u) {
        if(!reported) {
            printf("STARTUP FAULT BEFORE CLEAR: SW=%04lX Err=%04lX; reading alarm/history.\r\n",
                   (unsigned long)sw,(unsigned long)error);
            fault_detail();
        }
#if A2_STARTUP_CLEAR_FAULT
        printf("STARTUP RESET: attempt 1/1; OFF verified; CW 0000 -> 0080 -> 0000.\r\n");
        /* Require SDO ACK, not an exact readback of the momentary reset bit.
         * Verify the effect afterwards using 6041 and 603F, with CW back at 0. */
        uint32_t reset=0x0080u;
        bool high=sdo_exchange(0x6040,0,&reset,2,true)==0;
        if(!high)printf("STARTUP RESET high not ACKed: 6040:00 abort=%08lX.\r\n",(unsigned long)last_abort);
        bool held=high && wait_ms(A2_STARTUP_RESET_PULSE_MS);
        bool low=write_verify(0x6040,0,2,0); /* Deassert even if high/wait failed. */
        if(!high || !held || !low) {
            if(setup_error==0u)setup_error=SETUP_STARTUP_CLEAR;
            printf("STARTUP RESET I/O failed; no enable.\r\n");return false;
        }
        start=HAL_GetTick();
        for(;;) {
            if(!read_value(0x6041,0,2,&sw) || !read_value(0x603F,0,2,&error))return false;
            if((sw&0x0004u)!=0u) {
                setup_error=SETUP_STARTUP_CLEAR;
                printf("STARTUP RESET: unexpected enabled state; no motion start.\r\n");return false;
            }
            if((sw&0x0008u)==0u && error==0u) {
                printf("STARTUP RESET OK: SW=%04lX Err=0000; servo OFF. Reconfiguring before motion.\r\n",
                       (unsigned long)sw);return true;
            }
            if((uint32_t)(HAL_GetTick()-start)>=A2_STARTUP_CLEAR_TIMEOUT_MS) {
                setup_error=SETUP_STARTUP_CLEAR;
                printf("STARTUP RESET FAILED: SW=%04lX Err=%04lX; no second attempt or enable.\r\n",
                       (unsigned long)sw,(unsigned long)error);return false;
            }
            if(!wait_ms(10))return false;
        }
#else
        setup_error=SETUP_INITIAL_STATE;
        printf("STARTUP fault clear disabled; no enable.\r\n");return false;
#endif
    }
    printf("STARTUP READY: servo OFF, no active drive error; fault-reset pulse not needed.\r\n");
    return true;
}

static bool stop_confirm_off(void) {
    uint32_t mask=irq_lock();
    A2_CycleRequestOff(&cycle);
    uint32_t count=cycle.feedback_count;
    bool running=cycle.running;
    irq_unlock(mask);
    if (running) {
        uint32_t start=DWT->CYCCNT;
        while (elapsed_us(start)<300000u && hw_generation==expected_generation) {
            (void)stack_service();
            mask=irq_lock();
            bool off=cycle.feedback_count>count && cycle.confirmed_cw==0u &&
                (cycle.sw&0x0004u)==0u && cycle.have_feedback &&
                (uint32_t)(cycle.now_us-cycle.feedback_us)<cycle.feedback_timeout_us;
            irq_unlock(mask);
            if (off) return true;
            osDelay(1);
        }
    }
    /* Fallback OFF request only. A failed cyclic path never triggers reset. */
    uint32_t zero=0, sw=0;
    if (sdo_exchange(0x6040,0,&zero,2,true) != 0) return false;
    uint32_t start=DWT->CYCCNT;
    do {
        if (!read_value(0x6041,0,2,&sw)) return false;
        if ((sw&0x0004u)==0u) return true;
        if (!wait_ms(10)) return false;
    } while (elapsed_us(start)<300000u);
    return false;
}

void canopen_task(void *argument) {
    (void)argument;
    uint32_t raw=0, sw=0, error=0, q=0, mask=0, baseline=0, start=0, next_log=0;
    bool started=false, off=false;
    printf("\r\n=== ASDA-A2 B | CANopenNode NATIVE RTOS 1KHZ PDO-CHECK SD-UDP-TCP RESILIENT-RECORDER UDP-DMA-V2 2026-10-18 ===\r\n");
    printf("Mode 7, T=%lu us; HOLD=%u; sine-test=%u.\r\n",
           (unsigned long)A2_CYCLE_US,(unsigned)A2_ENABLE_HOLD,
           (unsigned)A2_ENABLE_MOVE_TEST);
    printf("Requested active test >=%lu ms; native SYNC/PDO rate=%lu Hz.\r\n",
        (unsigned long)A2_TEST_DURATION_MS,(unsigned long)(1000000u/A2_CYCLE_US));
    if (SystemCoreClock<1000000u || SystemCoreClock%1000000u!=0u) {
        setup_error=SETUP_DWT; goto idle_without_stack;
    }
    cycles_per_us=SystemCoreClock/1000000u;
    CoreDebug->DEMCR |= CoreDebug_DEMCR_TRCENA_Msk;
    DWT->CTRL |= DWT_CTRL_CYCCNTENA_Msk; /* Do not reset a shared profiler counter. */
    start=DWT->CYCCNT;
    osDelay(2);
    if (DWT->CYCCNT==start) {setup_error=SETUP_DWT;goto idle_without_stack;}
    if (!A2_CycleInit(&cycle,A2_CYCLE_US,A2_TICK_BUDGET_US)) {
        setup_error=SETUP_LAYOUT;goto idle_without_stack;
    }
    /* 100,000 PUU = 1.125 degree with 32,000,000 PUU/rev.
     * The old 1,000-PUU commissioning guard is too tight for a +/-30 deg sine. */
    cycle.max_drift_puu = A2_MAX_DRIFT_PUU;
    printf("Budgets: tick=%u us, SYNC interval-warn=%u us, request-to-SOF limit=%lu us; tracking guard=%ld PUU.\r\n",
           (unsigned)A2_TICK_BUDGET_US,(unsigned)A2_SYNC_BUDGET_US,
           (unsigned long)A2_SYNC_START_LIMIT_US,(long)cycle.max_drift_puu);
    OD_PERSIST_COMM.x1005_COB_ID_SYNCMessage=0x40000080u;
    OD_PERSIST_COMM.x1006_communicationCyclePeriod=0;
    node.CANHandle=&hfdcan2;
    node.HWInitFunction=a2_hw_init;
    node.timerHandle=&htim7;
    node.desiredNodeID=A2_MASTER_NODE;
    node.baudrate=1000; /* Metadata only: hardware registers are checked below. */
    int ret=canopen_app_init(&node);
    expected_generation=hw_generation;
    printf("CANopen init=%d; master node=%u; drive node=%u\r\n",ret,node.activeNodeID,A2_DRIVE_NODE);
    if (ret!=0 || node.canOpenStack==NULL || node.canOpenStack->CANmodule==NULL ||
        !node.canOpenStack->CANmodule->CANnormal || node.activeNodeID!=A2_MASTER_NODE ||
        node.canOpenStack->SDOclient==NULL) {
        setup_error=SETUP_STACK;goto idle_without_stack;
    }
    started=true;
    if (hw_error!=0u) {setup_error=hw_error;goto cleanup;}
    if (!nominal_bitrate_ok()) {setup_error=SETUP_BITRATE;goto cleanup;}
    if (!nominal_timer_ok()) {setup_error=SETUP_TICK;goto cleanup;}
    CO_SYNC_initCallbackPre(node.canOpenStack->SYNC,NULL,foreign_sync);
    CO_EM_initCallbackRx(node.canOpenStack->em,emcy_received);
    CO_HBconsumer_initCallbackNmtChanged(node.canOpenStack->HBcons,0,NULL,hb_changed);
    CO_HBconsumer_initCallbackTimeout(node.canOpenStack->HBcons,0,NULL,hb_lost);
    CO_HBconsumer_initCallbackRemoteReset(node.canOpenStack->HBcons,0,NULL,hb_lost);
    irq_ready=true;

    ASDA_A2_Diagnostics timing;
    ASDA_A2_GetDiagnostics(&timing);
    baseline=timing.ticks; start=DWT->CYCCNT;
    for (;;) {
        ASDA_A2_GetDiagnostics(&timing);
        if ((uint32_t)(timing.ticks-baseline)>=200u) break;
        if (elapsed_us(start)>500000u || !stack_service()) {setup_error=SETUP_TICK;goto cleanup;}
        osDelay(1);
    }
    if (timing.max_tick_error_us>A2_TICK_BUDGET_US) {setup_error=SETUP_TICK;goto cleanup;}
    printf("TIM7 measured: 200 ticks; max tick error=%lu us.\r\n",(unsigned long)timing.max_tick_error_us);
    /* Validate the intended Delta interface before any startup reset write. */
    if (!expect_value(0x2101,0,2,0x000B) || !expect_value(0x60C1,0,1,3)) goto cleanup;
    drive_claimed=true;
    if(!startup_prepare_drive())goto cleanup;
    for (uint8_t sub=1;sub<=3;++sub) if (!read_value(0x60C1,sub,2,&raw)) goto cleanup;
    if (!read_value(0x2309,0,2,&raw)) goto cleanup;
    printf("P3-09=%04lX (unchanged).\r\n",(unsigned long)raw);
    if (raw!=0x5055u) {setup_error=SETUP_READBACK;goto cleanup;}
    drive_claimed=true;
    if (!configure_drive()) goto cleanup;
    if (!read_value(0x6064,0,4,&q)) goto cleanup;
    /* Ensure the same OFF/no-fault precondition immediately before NMT start. */
    if (!read_value(0x6041,0,2,&sw) || !read_value(0x603F,0,2,&error) ||
        (sw&0x000Cu)!=0u || error!=0u) {setup_error=SETUP_INITIAL_STATE;goto cleanup;}
    if(!A2_LoggerBegin(A2_CYCLE_US,A2_TEST_DURATION_MS,A2_ENABLE_MOVE_TEST!=0)) {
        printf("LOG WARNING: recorder unavailable; motion remains independent.\r\n");
    }
    if (!send_nmt(1) || !wait_ms(20)) {setup_error=SETUP_HAL;goto cleanup;}
    mask=irq_lock();
    read_tx_events();
    tx_event_count=0;sync_min_us=UINT32_MAX;sync_max_us=0;sync_max_error_us=0;have_sync_stamp=false;
    memset(&sync_timing,0,sizeof(sync_timing));memset(sync_request_stamps,0,sizeof(sync_request_stamps));
    sync_before_armed=false;
    cycle.target=signed_value(q);cycle.wanted_cw=0;
    native_rx_seen=native_rx_updates;off_mode=false;reprime_wait=false;
    native_command();
    CO_NMT_sendInternalCommand(node.canOpenStack->NMT,CO_NMT_ENTER_OPERATIONAL);
    irq_unlock(mask);
    start=DWT->CYCCNT;
    while(CO_NMT_getInternalState(node.canOpenStack->NMT)!=CO_NMT_OPERATIONAL) {
        if(elapsed_us(start)>50000u || !stack_service()){setup_error=SETUP_INITIAL_STATE;goto cleanup;}
        osDelay(1);
    }
    mask=irq_lock();
    bool run_ok=A2_CycleStart(&cycle,mono_us,signed_value(q));
    bool primed=run_ok && native_prime_off();
    irq_unlock(mask);
    if(!primed){setup_error=SETUP_HAL;goto cleanup;}
    printf("Native TPDO prime -> SYNC producer -> RPDO/OD feedback; CW=0000.\r\n");

    start=clock_us();next_log=start;
    for (;;) {
        if (!stack_service()) goto cleanup;
        ASDA_A2_Diagnostics d;ASDA_A2_GetDiagnostics(&d);
        uint32_t now=clock_us();
        if (d.fault!=0u || stop_requested) goto cleanup;
        mask=irq_lock();bool ready=A2_CycleLockReady(&cycle,A2_STABLE_LOCK_US);irq_unlock(mask);
        if (ready) break;
        if ((uint32_t)(now-start)>A2_ACQUIRE_TIMEOUT_US) {setup_error=SETUP_LOCK;goto cleanup;}
        if ((int32_t)(now-next_log)>=0) {print_diagnostics("WARMUP");next_log=now+500000u;}
        osDelay(1);
    }
#if A2_ENABLE_HOLD
    mask=irq_lock();
    bool diag_ready=cycle.running && cycle.have_feedback &&
                    (uint32_t)(cycle.now_us-cycle.feedback_us)<cycle.feedback_timeout_us;
    bool refreshed=diag_ready && A2_CycleRefreshTarget(&cycle);
#if A2_ENABLE_MOVE_TEST
    int32_t sine_origin=cycle.target;
#endif
    irq_unlock(mask);
    if (!diag_ready) {
        setup_error=SETUP_DIAG;
        printf("TPDO1 feedback missing or stale. No enable.\r\n");
        goto cleanup;
    }
    if (!refreshed) {setup_error=SETUP_ENABLE;goto cleanup;}

#if A2_ENABLE_MOVE_TEST
    if (!build_sine_points(sine_origin)) {
        setup_error=SETUP_MOVE;
        printf("SINE TEST preparation failed. No motion requested.\r\n");
        goto cleanup;
    }
    printf("Prepared sine trajectory: origin=%ld PUU, amplitude=%ld PUU (+/-%ld mdeg), "
           "period=%lu ms, cycles=%u, total-points=%lu, stored-points=%lu.\r\n",
           (long)sine_origin,(long)sine_amplitude_puu(),(long)A2_SINE_AMPLITUDE_MDEG,
           (unsigned long)A2_SINE_PERIOD_MS,(unsigned)A2_SINE_CYCLES,
           (unsigned long)A2_SINE_POINT_COUNT,(unsigned long)A2_SINE_TABLE_POINTS);
#endif

    /* Preload the refreshed measured point for five complete cycles. */
    start=clock_us();
    while ((uint32_t)(clock_us()-start)<5u*A2_CYCLE_US) {
        if (!stack_service() || cycle_faulted() || stop_requested) goto cleanup;
        osDelay(1);
    }
    mask=irq_lock();
    int64_t drift=(int64_t)cycle.actual-(int64_t)cycle.target;
    bool enabled=drift<=cycle.max_drift_puu && drift>=-(int64_t)cycle.max_drift_puu &&
                 A2_CycleEnableHold(&cycle,A2_STABLE_LOCK_US);
    irq_unlock(mask);
    if (!enabled) {setup_error=SETUP_ENABLE;goto cleanup;}
    printf("Requesting measured-position HOLD via cyclic CW=000F.\r\n");

    /* First prove that the enabled HOLD state is actually visible in feedback. */
    start=clock_us();next_log=start;
    bool hold_observed=false;
    while ((uint32_t)(clock_us()-start)<A2_MOVE_PREHOLD_US) {
        if (!stack_service() || cycle_faulted() || stop_requested) goto cleanup;
        ASDA_A2_Diagnostics d;ASDA_A2_GetDiagnostics(&d);
        uint32_t now=clock_us();
        if ((d.sw&0x5004u)==0x5004u) hold_observed=true; /* ON + IP + SYNC */
        if ((int32_t)(now-next_log)>=0) {print_diagnostics("PRE-MOVE HOLD");next_log=now+250000u;}
        osDelay(1);
    }
    if (!hold_observed) {setup_error=SETUP_ENABLE;goto cleanup;}

#if A2_ENABLE_MOVE_TEST
    mask=irq_lock();
    bool trajectory_started=cycle.have_feedback &&
        (uint32_t)(cycle.now_us-cycle.feedback_us)<cycle.feedback_timeout_us &&
        A2_CycleStartRepeatedTrajectory(&cycle,sine_points,A2_SINE_TABLE_POINTS,A2_SINE_CYCLES);
    irq_unlock(mask);
    if (!trajectory_started) {
        setup_error=SETUP_MOVE;
        printf("SINE TEST could not start. CW remains safe HOLD/OFF path.\r\n");
        goto cleanup;
    }
    printf("SINE TEST START: origin=%ld, amplitude=%ld PUU, period=%lu ms, CW=000F, T=%lu us.\r\n",
           (long)sine_origin,(long)sine_amplitude_puu(),(unsigned long)A2_SINE_PERIOD_MS,
           (unsigned long)A2_CYCLE_US);

    start=clock_us();next_log=start;
    const uint32_t sine_timeout_us=(A2_SINE_POINT_COUNT+50u)*A2_CYCLE_US;
    for (;;) {
        if (!stack_service() || cycle_faulted() || stop_requested) goto cleanup;
        ASDA_A2_Diagnostics d;ASDA_A2_GetDiagnostics(&d);
        uint32_t now=clock_us();
        if (!d.trajectory_active) break;
        if ((uint32_t)(now-start)>sine_timeout_us) {
            setup_error=SETUP_MOVE;
            printf("SINE TEST timeout.\r\n");
            goto cleanup;
        }
        if ((int32_t)(now-next_log)>=0) {print_diagnostics("SINE");next_log=now+250000u;}
        osDelay(1);
    }
    print_diagnostics("SINE COMPLETE");

    /* Final sine sample is exactly the original start position. */
    start=clock_us();next_log=start;
    while ((uint32_t)(clock_us()-start)<A2_MOVE_POSTHOLD_US) {
        if (!stack_service() || cycle_faulted() || stop_requested) goto cleanup;
        if ((int32_t)(clock_us()-next_log)>=0) {
            print_diagnostics("POST-SINE HOLD");
            next_log=clock_us()+250000u;
        }
        osDelay(1);
    }
#else
    start=clock_us();next_log=start;
    while ((uint32_t)(clock_us()-start)<A2_HOLD_TIME_US) {
        if (!stack_service() || cycle_faulted() || stop_requested) goto cleanup;
        ASDA_A2_Diagnostics d;ASDA_A2_GetDiagnostics(&d);
        uint32_t now=clock_us();
        if ((int32_t)(now-next_log)>=0) {print_diagnostics("HOLD");next_log=now+500000u;}
        osDelay(1);
    }
#endif
#else
    printf("OFF-only test complete; no enabling controlword was requested.\r\n");
#endif
cleanup:
    mask=irq_lock();A2_CycleRequestOff(&cycle);irq_unlock(mask);
    print_diagnostics("RESULT BEFORE STOP");
    ASDA_A2_Diagnostics cause;
    ASDA_A2_GetDiagnostics(&cause);
    print_tx_cause(&cause);
    if(cause.link_recovery.observed) {
        printf("LINK FIRST: flags=%08lX PSR=%08lX ECR=%08lX time=%lu us\r\n",
            (unsigned long)cause.link_recovery.first_flags,
            (unsigned long)cause.link_recovery.first_psr,
            (unsigned long)cause.link_recovery.first_ecr,
            (unsigned long)cause.link_recovery.first_us);
    }
    if (cause.fault!=0u) {
        printf("FAULT SNAPSHOT: Target=%ld Actual=%ld Diff=%d Fault=%08lX. "
               "Native stop requested; guard=%ld PUU.\r\n",
               (long)cause.fault_target,(long)cause.fault_actual,(int)cause.fault_difference,
               (unsigned long)cause.fault,(long)A2_MAX_DRIFT_PUU);
    }
    if (drive_claimed) {
        off=stop_confirm_off();
        if (off) {
            mask=irq_lock();
            (void)native_period(0);A2_CycleHalt(&cycle);
            if(node.canOpenStack->TPDO[0].transmissionType==254u)(void)native_type(1);
            irq_unlock(mask);
            bool preop=send_nmt(0x80);
            printf("STOP: OFF confirmed; native SYNC producer stopped; PRE-OP sent=%u.\r\n",(unsigned)preop);
        } else {
            setup_error=SETUP_STOP;
            printf("STOP: OFF NOT CONFIRMED. Use hardware E-stop. Only CW=0 remains requested.\r\n");
            /* Preserve any working OFF/SYNC path instead of dropping SYNC
             * while an unverified servo might still be enabled. */
        }
    }
    ASDA_A2_Diagnostics final;
    ASDA_A2_GetDiagnostics(&final);
    if (final.error!=0u || (final.sw&0x0008u)!=0u) fault_detail();
    if(off || !cycle.running)A2_LoggerEnd(final.fault,setup_error,link_recovery.observed);
    printf("Setup error=%lu; cyclic fault=%08lX; last SDO=%04X:%02X abort=%08lX. No runtime reset/restart.\r\n",
        (unsigned long)setup_error,(unsigned long)final.fault,last_index,last_sub,(unsigned long)last_abort);
    uint32_t recorder_report=HAL_GetTick();
    for (;;) {
        if (started) (void)stack_service();
        if((uint32_t)(HAL_GetTick()-recorder_report)>=2000u) {
            recorder_report=HAL_GetTick();A2_LoggerPrintStatus();
        }
        osDelay(1);
    }
idle_without_stack:
    printf("A2 startup stopped, setup error=%lu. No servo enable.\r\n",(unsigned long)setup_error);
    for (;;) osDelay(1000);
}
