#ifndef A2_STORAGE_BOARD_H
#define A2_STORAGE_BOARD_H
#include <stdbool.h>
#include <stdint.h>
bool A2_StorageBoardInit(void);
bool A2_StorageRamInit(void);
bool A2_StorageCardInit(void);
void A2_StorageInvalidate(void);
uint32_t A2_StorageLastError(void);
uint32_t A2_StorageLastStage(void);
uint64_t A2_StorageCardBytes(void);
void SDMMC1_IRQHandler(void);
#endif
