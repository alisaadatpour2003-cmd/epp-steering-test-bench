#ifndef A2_LOG_FORMAT_H
#define A2_LOG_FORMAT_H
#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include <stdatomic.h>
_Static_assert(ATOMIC_INT_LOCK_FREE==2 && ATOMIC_BOOL_LOCK_FREE==2,"ISR logging requires lock-free atomics");
/* Wire and disk fields are little-endian; no compiler packing is required. */
typedef struct {
 uint32_t sequence,time_us;
 int32_t target,actual;
 uint16_t sw,error,cw,flags;
 uint32_t link_events,feedback_sequence;
} A2_LogRecord;
enum {A2_LOG_NEW_FEEDBACK=1u,A2_LOG_TRAJECTORY=2u,A2_LOG_FAULT=4u,
      A2_LOG_NEXT_SYNC_COMMAND=8u,A2_LOG_STORAGE_WARNING=16u};
typedef struct {
 char magic[4];uint16_t version,header_bytes;
 uint32_t uid[3],test_id,cycle_us,requested_ms,record_bytes,counts_per_rev;
 int32_t amplitude_mdeg;uint32_t sine_period_ms,flags;
 char motor_id[32];uint8_t reserved[424];uint32_t crc;
} A2_LogHeader;
typedef struct {
 char magic[4];uint16_t version,footer_bytes;
 uint32_t test_id,records,duration_us,fault,archive_dropped,live_dropped;
 uint32_t link_events,records_crc,header_crc,reason,reserved[3],crc;
} A2_LogFooter;
typedef struct {
 char magic[4];uint16_t version,record_bytes;
 uint32_t uid[3],test_id,packet_sequence,first_sequence;
 uint16_t count,flags;uint32_t payload_crc;
} A2_UdpHeader;
typedef struct {
 char magic[4];uint16_t version,flags;uint32_t uid[3],test_id;
 uint64_t bytes;uint32_t file_crc,header_crc;uint8_t reserved[8];
} A2_TcpHeader;
typedef struct {char magic[4];uint32_t test_id;uint64_t bytes;uint32_t file_crc,status;} A2_TcpAck;
_Static_assert(sizeof(A2_LogRecord)==32,"record ABI");
_Static_assert(sizeof(A2_LogHeader)==512,"file header ABI");
_Static_assert(sizeof(A2_LogFooter)==64,"file footer ABI");
_Static_assert(sizeof(A2_UdpHeader)==40,"UDP ABI");
_Static_assert(sizeof(A2_TcpHeader)==48,"TCP ABI");
_Static_assert(sizeof(A2_TcpAck)==24,"ACK ABI");
typedef struct {
 A2_LogRecord *data;uint32_t capacity;
 _Atomic uint32_t head,tail;
} A2_LogRing;
void A2_RingInit(A2_LogRing*,A2_LogRecord*,uint32_t capacity);
bool A2_RingPush(A2_LogRing*,const A2_LogRecord*);
uint32_t A2_RingAvailable(const A2_LogRing*);
uint32_t A2_RingPeek(const A2_LogRing*,A2_LogRecord*,uint32_t maximum);
void A2_RingConsume(A2_LogRing*,uint32_t count);
/* Immutable archive: tail remains zero until the next test, so retries can
 * replay from sequence zero without losing data already written to SD. */
uint32_t A2_ArchivePeek(const A2_LogRing*,uint32_t offset,A2_LogRecord*,uint32_t maximum);
uint32_t A2_LogCrc32(uint32_t previous,const void*,size_t bytes);
#endif
