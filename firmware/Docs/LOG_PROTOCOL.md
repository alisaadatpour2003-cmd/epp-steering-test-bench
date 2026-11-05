# A2 logging protocol v1

All integers are little-endian. CRC is IEEE CRC32 (polynomial 0xEDB88320), compatible with Python `zlib.crc32`, initial argument zero. The Cortex-M7 struct sizes and ARM/host ABI are asserted. No native pointers or C `bool` are stored. Version is 1.

## Sample: 32 bytes

| Offset | Type | Meaning |
|---:|---|---|
| 0 | u32 | Sample sequence; starts at zero for each test |
| 4 | u32 | Microseconds relative to first sample, modulo 2^32 |
| 8 | i32 | Command position in PUU for the NEXT SYNC |
| 12 | i32 | Most recently committed actual position in PUU |
| 16 | u16 | Statusword 6041 |
| 18 | u16 | Error code 603F |
| 20 | u16 | Command controlword for next SYNC |
| 22 | u16 | Flags: bit0 new feedback, bit1 trajectory, bit2 software fault, bit3 next-SYNC command |
| 24 | u32 | Cumulative link events observed in current run |
| 28 | u32 | Feedback sequence counter |

Capture occurs after native RPDO commit and supervisor update, before the next native TPDO command is sent. Time/sequence mark the capture, not drive-internal sampling time. An unchanged feedback counter can appear on consecutive samples. Torque/current/velocity/temperature are not mapped. A five-minute acquisition cannot wrap relative microseconds; longer recordings wrap every ~71.6 minutes and must be unwrapped offline.

## SD file: header + records + footer

Header, 512 bytes:

| Offset | Type | Meaning |
|---:|---|---|
| 0 | char[4] | A2LG |
| 4 | u16,u16 | version=1, header_bytes=512 |
| 8 | u32[3] | STM32 UID words |
| 20 | u32 | Test ID, unique on the current card/board history |
| 24 | u32 | Cycle in us |
| 28 | u32 | Requested active duration in ms |
| 32 | u32 | Record bytes=32 |
| 36 | u32 | PUU per gearbox output revolution |
| 40 | i32 | Sine amplitude in output millidegrees, zero for HOLD |
| 44 | u32 | Sine period in ms, zero for HOLD |
| 48 | u32 | Profile flags: bit0 sine |
| 52 | char[32] | Configured motor ID, NUL terminated UTF-8 |
| 84 | byte[424] | Reserved zero |
| 508 | u32 | CRC of bytes 0..507 |

Footer, 64 bytes:

| Offset | Type | Meaning |
|---:|---|---|
| 0 | char[4] | A2EN |
| 4 | u16,u16 | version=1, footer_bytes=64 |
| 8 | u32 | Test ID |
| 12 | u32 | Number of stored records |
| 16 | u32 | Last stored record time_us |
| 20 | u32 | Latched cyclic fault mask |
| 24 | u32 | Archive queue drops; any nonzero value invalidates complete acquisition |
| 28 | u32 | Live queue/socket drops counted on board (network loss after send is not measurable here) |
| 32 | u32 | Link events |
| 36 | u32 | Incremental CRC of records only |
| 40 | u32 | Header CRC |
| 44 | u32 | Setup/end reason (existing setup_error code) |
| 48 | u32[3] | Reserved zero |
| 60 | u32 | Footer CRC of bytes 0..59 |

No footer is claimed after SD failure; `.TMP` remains. `.A2L` means finalized file, not a passing motor. Interpret fault/reason/archive_dropped. Sequence can have gaps only when a loss is explicitly declared; the receiver flags such tests as failed.

## UDP live

Destination configured PC:5500. Header 40 bytes, then count*32 bytes:

| Offset | Type | Meaning |
|---:|---|---|
| 0 | char[4] | A2UD |
| 4 | u16,u16 | version=1, record_bytes=32 |
| 8 | u32[3] | Board UID |
| 20 | u32 | Test ID |
| 24 | u32 | Packet sequence (board live worker lifetime) |
| 28 | u32 | First record sequence |
| 32 | u16,u16 | count, flags (currently zero) |
| 36 | u32 | CRC of record payload |

Default batch 20, packet <=680 bytes. About 50 packets/s, all 1000 samples/s represented while link/queues permit. Queue is flushed after at most approximately 20 ms of normal task service; no hard network latency guarantee. No retransmission, flow control or archive dependence on UDP.

## TCP completed file

Board connects to PC:5501, one file per connection. Header 48 bytes, then exactly `bytes` file bytes (including SD header/footer):

| Offset | Type | Meaning |
|---:|---|---|
| 0 | char[4] | A2FT |
| 4 | u16,u16 | version=1, flags=0 |
| 8 | u32[3] | Board UID |
| 20 | u32 | Test ID |
| 24 | u64 | Entire file length |
| 32 | u32 | CRC of entire file |
| 36 | u32 | CRC of this 48-byte header with this field zeroed |
| 40 | byte[8] | Reserved zero |

PC rejects unreasonable size (default <=2048 MB), bad CRC, invalid footer/count/identity. It writes a temporary local file, fsyncs it, validates, renames into its archive, fsyncs the directory on POSIX, and only then responds:

ACK 24 bytes: `A2OK` (4), test_id:u32, bytes:u64, file_crc:u32, status:u32=0.

The uploader checks every ACK field and stores `.A2L.ACK` on SD. Originals are always retained. Retry resends the whole file; same UID/test_id/file_crc is idempotent on PC. Card replacement can reuse test IDs, so PC filenames also include file CRC. CRC protects against accidental corruption; it is not an authenticated transport or cryptographic identity.

Connect/send are bounded to 1 second of socket inactivity; final application ACK allows 15 seconds for PC validation/fsync. These waits occur only in the low-priority archive task. A new active acquisition interrupts upload at the next send/read check; SD writer has a separate task and owns a separate file object. FatFs volume operations use a priority-inheriting mutex. No socket, filesystem, allocation or CRC loop occurs in the 1 kHz capture hook.

## 1 kHz capture semantics (SYNC-SLOT)

One 32-byte record per native producer SYNC callback, after OD feedback processing and before next command TPDO. `time_us` is measured TIM7 service time relative to the first record, not a fabricated ideal timestamp. Sequence is the sample index. `feedback_sequence=0` means no valid cyclic feedback yet; flag bit0 NEW_FEEDBACK indicates a new committed drive sample since the previous capture. A repeated feedback_sequence is preserved and is not relabeled as a new measurement. Flag bit3 NEXT_SYNC_COMMAND means target is the command primed for the next SYNC, while actual is the most recent drive feedback. Network datagram frequency and SD write-block frequency differ from the 1000-sample/s production rate. Binary ABI is unchanged.

## RESILIENT-RECORDER additions (ABI remains v1)

Record flag bit4=STORAGE_WARNING (media was unavailable at capture). Footer reserved[0..2] now record storage error count, file-attempt count, and first storage error stage. The receiver reports these as diagnostics; a fully recovered, zero-loss test is not failed merely for storage retries. Journal data remain in RAM until the next explicit test begin. Header test_id remains stable through SD replay while the unique 8.3 storage basename may differ. With SD mounted, the token is the next storage ID; if SD is initially unavailable it is a volatile boot/session token, not a globally unique persistent production ID. PC live CSV adds a receive-time suffix. Do not use this token as a motor serial number; motor_id is separate.
