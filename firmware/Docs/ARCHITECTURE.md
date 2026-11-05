# Native CANopenNode integration, 2026-10-15

This is an application on the supplied CanOpenSTM32 port, not a replacement CANopen implementation. `CANopenNode/` is byte-for-byte identical to the supplied project. Application-specific OD and code live outside the core. The STM32 wrapper/driver changes are reviewable in `PORT_CHANGES.diff`.

## Ownership and execution contexts

| Owner | Context | Work |
|---|---|---|
| `canopen_task` | CMSIS-RTOS2, High, 8192-byte stack | Initialize once, service `canopen_app_process`, native SDO client, NMT commands, one-shot commissioning sequence |
| `canopen_app_interrupt` | TIM7, 1 ms, IRQ priority 5 | Port OD lock, native SYNC, RPDO, application hooks, TPDO |
| repository HAL callbacks | FDCAN2 IRQ priority 5 | Dispatch RX through registered CANopenNode buffers; drain native software TX queue |
| application TX observer | TIM7 before native SYNC | Read FDCAN TX events; verify PDO and SYNC completion and timestamp jitter |
| `defaultTask` | existing FreeRTOS normal task | Original LwIP initialization and other original work |

No second task calls the stack process function. Do not call `ASDA_A2_TIM7_1ms` separately: the port invokes it from `rtBefore`. No raw CAN transmission, RX FIFO polling, or user HAL RX callbacks coexist with the native stack.

The original 480 MHz H743 clock, FDCAN2 PB12/PB13, 80 MHz kernel, nominal 1 Mbps, TIM7 1 ms setup, TIM6 HAL timebase and FreeRTOS settings are retained. The repository port reads CubeMX hardware timing; `node.baudrate=1000` alone does not program the peripheral. Hardware registers are checked at startup.

## Dictionary and PDO directions

TPDO/RPDO are named from the owner's perspective. A master TPDO is a drive RPDO.

| Wire | Master node 10 | Drive node 1 |
|---|---|---|
| `201`, 8 bytes | native TPDO1, `1800/1A00`, local `2100` | RPDO1, `1400/1600`, `60C1:01,02,03 + 6040` |
| `181`, 8 bytes | native RPDO1, `1400/1600`, local `2101` | TPDO1, `1800/1A00`, `6041 + 603F + 6064` |
| `080`, DLC 0 | native producer, local `1005=40000080` | consumer, remote `1005=80` |
| `601/581` | native SDO client, local `1280` | drive SDO server |
| `701` | native heartbeat consumer `1016:01=000101F4` | producer `1017=100 ms` |
| `081` | native EMCY consumer callback | drive EMCY producer |
| `70A` | local heartbeat producer, 1000 ms | optional monitor |

The local `2100` entries are `positionLow:u16`, `positionHigh:u16`, `difference:i16`, `controlword:u16`. The local `2101` entries are `statusword:u16`, `errorcode:u16`, `actualPosition:i32`. These local application records are SDO read-only; their PDO attributes enable the intended direction. The app writes its command record in RAM under the OD lock.

The feedback OD extension is installed *before* `CO_CANopenInitPDO`, because native PDO mapping caches OD IO descriptors. Its marker advances only after the final 32-bit position field is written. `rtAfterRPDO` then copies the complete status/error/position record under the same OD lock.

`Tools/generate_od.py` derives an application dictionary from the supplied DS301 example without editing it. `Application/OD/ASDA_A2_Master.eds` describes the local master, not the servo. The generator is the editable source for the added records/defaults; importing EDS into CANopenEditor is optional. The supplied `.xpd` in the upstream example remains the original template, not this application dictionary.

## Native synchronous pipeline

CANopenNode's documented synchronous order is SYNC, application RPDO processing, application update, TPDO. The previous raw sender's delayed SYNC is therefore replaced by a one-cycle reference pipeline:

1. Hold native producer period at zero; switch local TPDO transmission type to 254.
2. Request one OFF TPDO using public `CO_TPDOsendRequest`; native processing emits it. Wait for its actual TX event.
3. Restore local type 1 and enable the native SYNC producer at 10000 us.
4. Each SYNC consumes the previous reference at the servo. The following native TPDO carries the reference for the next SYNC.
5. Before that next SYNC, require the previous PDO's TX event. Missing confirmation pauses SYNC, latches a fault and attempts the OFF priming path.

The native SYNC timer can already be accumulated while period is zero; an immediate first SYNC is harmless because priming has already completed. All cyclic transmission still goes through `CO_process_TPDO`; the application's private ring records expected controlwords for verification, not CAN frames for transmission.

A waypoint is advanced once per SYNC. There is no catch-up burst after a missed timer service. The final point requires a subsequent SYNC and its TX event before trajectory completion is declared. Feedback delivered after a SYNC is applied by native RPDO at the next SYNC; target and measured position are thus not a zero-latency pair.

## Supervision and shutdown

The original limits are retained: timer service error 40 us, wire SYNC error 150 us, received-feedback age 100 ms, following-error guard 100000 PUU. The user-confirmed resolution is 32M PUU/rev. The optional profile remains +/-30 degrees, 10-second period, three periods. The ACK-RETRY revision defaults to HOLD only (MOVE_TEST=0). `difference` stays zero for the working interface-B `60C0=-2` setup.

Faults are latched for deadline failure, TX/ACK failure, stale feedback, drive error, loss of SYNC lock, following error, foreign SYNC, FIFO loss, wire timing, stack reset, unexpected state, stop request or heartbeat failure. Hardware error notification latches a fault before the upstream driver's bus-off recovery can clear the hardware indication. Bus recovery does not authorize motion restart.

Normal shutdown requests CW zero through native TPDO, waits for fresh OFF feedback, disables the local SYNC period and sends targeted PRE-OP. The fallback only requests OFF by SDO and verifies statusword; it never resets a fault. If OFF cannot be verified, logs explicitly say so and any surviving OFF path remains active.

Stack communication reset stops the 1 ms source, invalidates application readiness, disables/clears the driver's module reference and frees objects before reinitializing. HAL callbacks ignore an unavailable module. The motion workflow observes a generation counter and does not resume. Reset/init failure cannot leave the process loop dereferencing a null stack. Remote bootup, non-operational heartbeat and EMCY also stop an active test.

`CO_CONFIG_*` flags are centralized in `Core/Inc/canopen_config.h`, included by the target header for every translation unit. Critical-section macros retain the incoming PRIMASK and use `__DMB`. The application never blocks or calls RTOS services from native RT hooks/driver callbacks.

This is a CiA 301 stack integration with a device-specific ASDA-A2 interface-B motion controller. It is not a generic CiA 402 state-machine library or a claim of CANopen certification. Persistent parameter storage is disabled. No PDO motion test on physical hardware was performed for this refactor.

## Port modifications

- Weak OD setup and RT hooks avoid moving servo-specific code into the stack core.
- A weak CAN hardware-error hook preserves a failure event across driver recovery.
- Init errors propagate to the application; PRE-OP is the initial local state.
- Communication-reset lifecycle protects IRQ/module/stack pointers.
- `CO_STM32_TX_EVENT_TRACE` optionally asks the existing native sender to store TX events; it does not add a sender.
- Target configuration is shared globally; memory barriers and original PRIMASK critical sections are retained.

CubeIDE Debug and Release select the same application/stack source roots, exclude `CANopenNode/example`, and use project-relative include/build paths. `Tools/build_firmware.py` is a reproducible GNU Arm build of the actual supplied HAL/FreeRTOS/LwIP source selection. It supplements the IDE, not CubeMX code generation.

References: [CanOpenSTM32](https://github.com/CANopenNode/CanOpenSTM32), the bundled core's `301/CO_SYNC.h`, `301/CO_PDO.h`, `301/CO_SDOclient.h`, `301/CO_NMT_Heartbeat.h` and `301/CO_HBconsumer.h`.

## Bounded ACK recovery — 2026-10-17

One pure ACK error (HAL PEA, LEC=3) may use existing hardware retransmission when BO/EW/EP and native CAN errors are clear. Confirmation requires both native TX-event ledger completion and hardware TXBRP/TXBTO completion within 2000 us. Only its handled HAL sticky PEA bit is cleared. A second ACK error in the run, missing confirmation or other fault still stops the controller. No software counter is promoted to an ACK. See README_ACK_RETRY_FA.md and Tests/test_ack_recovery.py. This corrects the earlier unconditional abort on any protocol callback; it does not identify or repair the physical ACK-loss source.

## SD and network logging addition (2026-10-17)

A 32-byte record is copied from rtAfterRPDO into two separate lock-free SPSC rings at every produced SYNC. The archive ring uses 2 MiB of board SDRAM. A dedicated task drains it in 4 KiB blocks to FatFs (FAT32/exFAT), with finite IDMA waits and explicit cache maintenance. Logger failure or archive overflow latches A2_FAULT_LOG; UDP loss only increments display-drop counters.

Two separate socket owners implement batched live UDP and post-test TCP file delivery. TCP requires application ACK after PC file CRC validation and fsync; SD originals are retained. Unfinished .TMP files are never represented as completed .A2L files. Read README_SD_UDP_TCP_FA.md and Docs/LOG_PROTOCOL.md for setup, binary layout and limits. The existing one-test-per-boot controller and native CANopen ownership remain.

> Current revision: STARTUP-CLEAR 2026-10-17. One conditional fault-clear attempt at boot is now enabled; runtime fault recovery never restarts motion. README_STARTUP_CLEAR_FA.md supersedes older no-reset/default-profile descriptions.

Startup clear is a single boot-only action before drive configuration. It reads and reports current/history faults, confirms OFF, requests PRE-OP, uses SDO ACK for a one-shot 0x80 pulse, deasserts it, and requires fresh OFF/fault-clear/603F=0. It is never called from runtime stop/recovery. No-SD defaults to SINE; SD defaults to HOLD.

> Current: SYNC-SLOT + STARTUP-CLEAR, 2026-10-17. Both variants default to SINE. Read README_SYNC_1KHZ_FA.md; it supersedes historical interval-stop/default-profile descriptions.

Realtime: existing TIM7 1kHz hardware source; live clock/register verification added. Native producer schedule unchanged. Timing capture at end of rtBefore pairs each generated SYNC with its successful Tx event SOF. Interval deviation >150us is telemetry; per-request start delay >500us faults, alongside existing ACK-before-next-SYNC and tick/drive/HB/feedback/tracking guards. SOF is not completion. In SD build each SYNC callback pushes one 32-byte timestamped record; actual RPDO feedback commit and freshness flags precede it. SD/network I/O stays in tasks. Defaults are SINE in both variants.

> Current revision: RESILIENT-RECORDER 2026-10-17. README_RESILIENT_5MIN_FA.md supersedes older stop-on-log-error and 2-MiB-ring descriptions. Five-minute SINE is enabled; storage/UDP are independent observers.

Recorder retains a 16-MiB immutable archive (tail=0) for the default 300-second profile; write/sync failure preserves TMP and retries a new file from sample zero. Capture and live delivery do not fault the motion supervisor. End publishes completion but never waits for media. UDP diagnostics use netif snapshots in the TCP/IP thread; PC persists valid UDP rows. CAN warning/passive status is advisory only while actual ACK-before-next-SYNC, feedback and all other control guards hold. Bus-off remains fatal to motion; no runtime fault reset/resume. Whole firmware keeps recording/network tasks alive after stop.
