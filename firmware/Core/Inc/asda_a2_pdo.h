#ifndef ASDA_A2_PDO_H
#define ASDA_A2_PDO_H
#include <stdbool.h>
#include <stdint.h>

/* Volatile drive profile: RPDO1/TPDO1 active, PDOs 2..4 disabled in both
 * directions. Only active mapping entries count; unused slots are preserved.
 * Caller requests PRE-OP and verifies Servo OFF before allowing repairs.
 * No heap, HAL, NMT, motion, reset, EEPROM or raw CAN operations here. */
typedef struct {
    void *context;
    bool (*read)(void *,uint16_t,uint8_t,uint8_t,uint32_t *);
    bool (*write)(void *,uint16_t,uint8_t,uint8_t,uint32_t);
    void (*mismatch)(void *,uint16_t,uint8_t,uint32_t,uint32_t);
} A2_PdoIo;
typedef struct {
    uint32_t reads,writes,mismatches,repaired;
    uint16_t failed_index;
    uint8_t failed_sub;
    bool verified;
} A2_PdoAudit;

/* Full audit BEFORE any mutation, repair only changed PDOs, then a second
 * complete audit. Any SDO/verification failure returns false: never enable.
 * allow_repair=false is strictly read-only (also on mismatch).
 * RPDO1 = [60C1:01/16, :02/16, :03/16, 6040:00/16].
 * TPDO1 = [6041:00/16, 603F:00/16, 6064:00/32]. */
bool A2_PdoEnsure(const A2_PdoIo *,uint8_t drive_node,bool allow_repair,A2_PdoAudit *);
#endif
