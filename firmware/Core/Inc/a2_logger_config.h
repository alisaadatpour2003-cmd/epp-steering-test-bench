#ifndef A2_LOGGER_CONFIG_H
#define A2_LOGGER_CONFIG_H
/* User settings. Actual capacity/sector count ALWAYS comes from the card. */
#define A2_LOG_ENABLED              1
#define A2_LOG_REQUIRED             0 /* Observer: I/O failure never stops motion. */
#define A2_LOG_CARD_NOMINAL_GB       128u /* Change to 256; diagnostic expectation, not geometry. */
#define A2_LOG_MIN_FREE_MB           64u
#define A2_LOG_PC_IP                 "192.0.2.10"
#define A2_LOG_UDP_PORT              5500u
#define A2_LOG_TCP_PORT              5501u
#define A2_LOG_MOTOR_ID              "UNASSIGNED"
#define A2_LOG_RING_RECORDS          524288u /* 16 MiB immutable test journal; 524.288 s at 1 kHz. */
#define A2_LOG_LIVE_RECORDS          2048u
#define A2_LOG_UDP_BATCH             20u   /* 20 samples/datagram, about 50 datagrams/s. */
#define A2_LOG_SD_IO_BYTES           4096u
#define A2_LOG_SYNC_INTERVAL_MS      1000u
#define A2_LOG_RETRY_MS              3000u
#define A2_LOG_RETRY_STORAGE_MS      2000u
#define A2_LOG_SD_TIMEOUT_MS         1000u
#define A2_LOG_TCP_ACK_TIMEOUT_MS    15000u /* PC validation and fsync, outside control task. */
#define A2_LOG_SDRAM_ADDRESS         0xC0000000u
#if A2_LOG_UDP_BATCH > 32u || A2_LOG_UDP_BATCH < 1u
#error "UDP batch must fit below Ethernet MTU."
#endif
#if !A2_LOG_RING_RECORDS || (A2_LOG_RING_RECORDS & (A2_LOG_RING_RECORDS-1u)) || A2_LOG_RING_RECORDS > 1048576u
#error "SDRAM ring must be a power of two and fit the 32 MiB SDRAM."
#endif
#if !A2_LOG_LIVE_RECORDS || (A2_LOG_LIVE_RECORDS & (A2_LOG_LIVE_RECORDS-1u))
#error "Live ring must be a power of two."
#endif
#if A2_LOG_SD_IO_BYTES < 512u || (A2_LOG_SD_IO_BYTES % 512u)
#error "SD I/O block size must be a multiple of 512 bytes."
#endif
#endif
