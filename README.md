# Electric Power Steering Test Bench

Portfolio source for an electric power steering (EPP) bench. The bench separates the vehicle-side CAN and SENT study from a Delta ASDA-A2 load-side servo. The retained firmware implements the load-side experiment and its recording pipeline. This repository includes a browser operator demo and two MATLAB/Simulink experiments.

## Control and recording

The STM32H743 firmware uses FreeRTOS and CANopenNode. TIM7 schedules a 1 kHz cyclic path. Startup reads and verifies the drive configuration, primes the drive while off, and uses RPDO1 in interpolated position mode. Transmit acknowledgements, heartbeat age and feedback freshness are supervised before and during the test.

The recorder stages fixed-width 32-byte samples in SDRAM and writes the completed archive to SD through FatFs. UDP carries a live monitor stream. The TCP handoff verifies and acknowledges the complete archive. A live UDP gap and an archive record drop have different meanings. [Firmware architecture](firmware/Docs/ARCHITECTURE.md) · [Binary protocol](firmware/Docs/LOG_PROTOCOL.md)

## Trajectory execution and hardware evidence

The motion firmware generates position references point by point and sends cyclic setpoints to the Delta ASDA-A2. In the retained IPM implementation, RPDO1 carries the position setpoints and encoder feedback is used to monitor following error. A short physical test exercised this command and feedback path.

The [commissioning clip](media/h7-servo-commissioning.mp4) shows physical servo motion. The October 2026 bring-up note describes the STM32H7 generating and sending position setpoints during a separate CSP experiment. The clip demonstrates actuation. The drive mode is documented in the accompanying note.

| Period | Work |
| --- | --- |
| August–October 2026 | Reviewed candidate bench scenarios and analyzed vehicle-side CAN and SENT captures. |
| October 2026 | Brought up STM32H7 trajectory generation on the physical servo and developed the feedback and logging path. |
| November–December 2026 | Preserved the FreeRTOS firmware baseline and worked with the team on the bench test sequence and operator interface. The browser demo illustrates that workflow. |

## Run the offline examples

Run the two commands below from the repository root with Python 3.10 or later. The example creates synthetic telemetry, checks UDP and archive CRCs, confirms corruption rejection, and converts the archive to CSV in a temporary directory. It opens no sockets and requires no hardware.

```sh
python examples/demo_recording.py
python firmware/PC/a2_receiver.py --help
```

Open [the HMI demo](hmi/index.html) in a browser. It starts paused mid-test. Resume or use the simulation menu to explore pass, fail, stale data, open guard, and archive-pending states. The three profiles cover a bench test, an end-of-line reference workflow and Delta engineering. The roles, vehicle data, safety states and archive are simulated. The HMI's only export is a demonstration CSV.

## Source layout and validation

- [Firmware and host tools](firmware) contain the controller, recorder, embedded network integration, host receiver and native test sources. The build-input manifest refers to matching STM32CubeH7 HAL and CMSIS, FreeRTOS, and LwIP files. Supply those dependency trees before running the GNU Arm build helper. Retained third-party source carries its original notices. The checked-in network addresses are documentation placeholders.
- [MATLAB/Simulink](matlab) contains the original 200 Hz drive experiment, the standalone UDP decoder and the R2025b feedback model. The saved model's 672-byte input and repeated Selector index differ from the 680-byte, six-column standalone decoder contract. Use the Python decoder to verify packets while reconciling the model.
- [HMI](hmi) contains the Persian browser demo. Bench control, identity management and permanent archive storage are separate integration tasks.
- The historical bench notes cover a short physical motion test of three cycles. A complete five-minute run and physical revalidation of the Ethernet DMA/CRC change are open. The supplied host tests and offline demos cannot establish those results. Any energized run requires its own approved fixture, operating limits and independently verified stop chain.

## Project history

The first commit is a filtered import of local commit `6dda32b31f496a825445a6931173371b1528932d`. It retains the original author, committer, dates and commit message. Its hash changes because the import extracts source, omits customer material, hardware design files and machine exports, and substitutes documentation network addresses. The current portfolio additions were committed separately.

## Related STM32 prototype history

A separate CubeIDE workspace in the EPP firmware archive contains the `universal` STM32F1 prototype. The three commits record `Ali Jafari` as the Git author. Ali Saadatpour identifies these changes as his work. The original author field is retained for comparison with the archive. The STM32H743 FreeRTOS test-bench baseline above remains the lineage of this repository.

| Original commit | Author date | Subject |
| --- | --- | --- |
| `91d8c6deae3991c3ab6cccd5534cd8b5994a10dd` | 2026-08-21 | initial commit |
| `701f0f8409d21685c80ab4b2fc0bce113e61792e` | 2026-08-24 | feat: added auto bus off management |
| `8c97e3f53196a5444d4c26b4b3d5507e8a9c8887` | 2026-08-25 | fix: fixed can bit timing |
