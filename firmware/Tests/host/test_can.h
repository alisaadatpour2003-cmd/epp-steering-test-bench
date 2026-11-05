#ifndef TEST_CAN_H
#define TEST_CAN_H
#include "301/CO_driver.h"
typedef struct {TestFrame frame;uint32_t at_us;} TestTx;
extern TestTx test_tx[16384];
extern size_t test_tx_count;
extern uint32_t test_now_us;
void test_can_clear(void);
void test_can_receive(CO_CANmodule_t*,uint16_t id,const uint8_t *data,uint8_t length);
#endif
