/* EWB STM32H743 NANO V6: MT48LC16M16A2 SDRAM + SDMMC1 microSD.
 * Uses the original 240 MHz HCLK / 3 = 80 MHz SDRAM clock and PLL2R=100 MHz
 * SDMMC kernel. No FDCAN clock/PLL setting is changed. No card formatting. */
#include "a2_storage_board.h"
#include "a2_logger_config.h"
#include "stm32h7xx_hal.h"
#include "cmsis_os2.h"
#include "ff.h"
#include "diskio.h"
#include <string.h>
#include <limits.h>
#include <stdio.h>
static SDRAM_HandleTypeDef memory;
static SD_HandleTypeDef card;
static osSemaphoreId_t sd_done;
static volatile bool sd_success;
static DSTATUS status=STA_NOINIT;
static uint64_t card_bytes;
static uint8_t bounce[A2_LOG_SD_IO_BYTES] __attribute__((aligned(32)));
static bool ram_ready;
static volatile uint32_t last_sd_error,last_sd_stage;
static void pins(GPIO_TypeDef *port,uint32_t bits,uint32_t af) {
 GPIO_InitTypeDef g={0};g.Pin=bits;g.Mode=GPIO_MODE_AF_PP;g.Pull=GPIO_NOPULL;
 g.Speed=GPIO_SPEED_FREQ_VERY_HIGH;g.Alternate=af;HAL_GPIO_Init(port,&g);
}
static bool command(uint32_t mode,uint32_t count,uint32_t reg) {
 FMC_SDRAM_CommandTypeDef c={.CommandMode=mode,.CommandTarget=FMC_SDRAM_CMD_TARGET_BANK1,
  .AutoRefreshNumber=count,.ModeRegisterDefinition=reg};
 return HAL_SDRAM_SendCommand(&memory,&c,100)==HAL_OK;
}
static bool ram_init(void) {
 __HAL_RCC_FMC_CONFIG(RCC_FMCCLKSOURCE_D1HCLK);__HAL_RCC_FMC_CLK_ENABLE();
 __HAL_RCC_SYSCFG_CLK_ENABLE();
 __HAL_RCC_GPIOC_CLK_ENABLE();__HAL_RCC_GPIOD_CLK_ENABLE();__HAL_RCC_GPIOE_CLK_ENABLE();
 __HAL_RCC_GPIOF_CLK_ENABLE();__HAL_RCC_GPIOG_CLK_ENABLE();
 HAL_SYSCFG_AnalogSwitchConfig(SYSCFG_SWITCH_PC2,SYSCFG_SWITCH_PC2_CLOSE);
 HAL_SYSCFG_AnalogSwitchConfig(SYSCFG_SWITCH_PC3,SYSCFG_SWITCH_PC3_CLOSE);
 pins(GPIOC,GPIO_PIN_0|GPIO_PIN_2|GPIO_PIN_3,GPIO_AF12_FMC);
 pins(GPIOD,GPIO_PIN_0|GPIO_PIN_1|GPIO_PIN_8|GPIO_PIN_9|GPIO_PIN_10|GPIO_PIN_14|GPIO_PIN_15,GPIO_AF12_FMC);
 pins(GPIOE,GPIO_PIN_0|GPIO_PIN_1|GPIO_PIN_7|GPIO_PIN_8|GPIO_PIN_9|GPIO_PIN_10|GPIO_PIN_11|GPIO_PIN_12|GPIO_PIN_13|GPIO_PIN_14|GPIO_PIN_15,GPIO_AF12_FMC);
 pins(GPIOF,GPIO_PIN_0|GPIO_PIN_1|GPIO_PIN_2|GPIO_PIN_3|GPIO_PIN_4|GPIO_PIN_5|GPIO_PIN_11|GPIO_PIN_12|GPIO_PIN_13|GPIO_PIN_14|GPIO_PIN_15,GPIO_AF12_FMC);
 pins(GPIOG,GPIO_PIN_0|GPIO_PIN_1|GPIO_PIN_2|GPIO_PIN_4|GPIO_PIN_5|GPIO_PIN_8|GPIO_PIN_15,GPIO_AF12_FMC);
 memory.Instance=FMC_SDRAM_DEVICE;
 memory.Init=(FMC_SDRAM_InitTypeDef){.SDBank=FMC_SDRAM_BANK1,.ColumnBitsNumber=FMC_SDRAM_COLUMN_BITS_NUM_9,
  .RowBitsNumber=FMC_SDRAM_ROW_BITS_NUM_13,.MemoryDataWidth=FMC_SDRAM_MEM_BUS_WIDTH_16,
  .InternalBankNumber=FMC_SDRAM_INTERN_BANKS_NUM_4,.CASLatency=FMC_SDRAM_CAS_LATENCY_3,
  .WriteProtection=FMC_SDRAM_WRITE_PROTECTION_DISABLE,.SDClockPeriod=FMC_SDRAM_CLOCK_PERIOD_3,
  .ReadBurst=FMC_SDRAM_RBURST_ENABLE,.ReadPipeDelay=FMC_SDRAM_RPIPE_DELAY_1};
 FMC_SDRAM_TimingTypeDef t={.LoadToActiveDelay=2,.ExitSelfRefreshDelay=6,
  .SelfRefreshTime=4,.RowCycleDelay=6,.WriteRecoveryTime=2,.RPDelay=2,.RCDDelay=2};
 uint32_t hz=HAL_RCC_GetHCLKFreq()/3u;
 if(hz>80000000u || hz<70000000u || HAL_SDRAM_Init(&memory,&t)!=HAL_OK)return false;
 if(!command(FMC_SDRAM_CMD_CLK_ENABLE,1,0))return false;
 HAL_Delay(1);
 if(!command(FMC_SDRAM_CMD_PALL,1,0) || !command(FMC_SDRAM_CMD_AUTOREFRESH_MODE,8,0) ||
    !command(FMC_SDRAM_CMD_LOAD_MODE,1,0x230u) ||
    HAL_SDRAM_ProgramRefreshRate(&memory,((hz/1000u)*64u/8192u)-20u)!=HAL_OK)return false;
 /* Address-line probe across all 32 MiB; not an exhaustive memory certification.
  * It runs only before logger capture; no existing SDRAM user is supported. */
 volatile uint32_t *p=(volatile uint32_t*)A2_LOG_SDRAM_ADDRESS;
 for(unsigned i=0;i<256;++i)p[i]=0xA55A0000u^i;
 for(unsigned i=0;i<256;++i)if(p[i]!=(0xA55A0000u^i))return false;
 for(unsigned bit=10;bit<25;++bit) {
  volatile uint32_t *q=(volatile uint32_t*)(A2_LOG_SDRAM_ADDRESS+(1u<<bit));
  *q=0x5AA50000u^bit;SCB_CleanInvalidateDCache_by_Addr((uint32_t*)q,32);
 }
 for(unsigned bit=10;bit<25;++bit) {
  volatile uint32_t *q=(volatile uint32_t*)(A2_LOG_SDRAM_ADDRESS+(1u<<bit));
  SCB_InvalidateDCache_by_Addr((uint32_t*)q,32);
  if(*q!=(0x5AA50000u^bit))return false;
 }
 /* A missing address line can alias a probe onto the base, not another probe. */
 for(unsigned i=0;i<256;++i)if(p[i]!=(0xA55A0000u^i))return false;
 printf("LOG SDRAM: 32 MiB address probe passed; ring=%lu KiB.\r\n",(unsigned long)(A2_LOG_RING_RECORDS*32u/1024u));
 return true;
}
static bool sd_init(void) {
 __HAL_RCC_GPIOC_CLK_ENABLE();__HAL_RCC_GPIOD_CLK_ENABLE();
 pins(GPIOC,GPIO_PIN_8|GPIO_PIN_9|GPIO_PIN_10|GPIO_PIN_11|GPIO_PIN_12,GPIO_AF12_SDIO1);
 pins(GPIOD,GPIO_PIN_2,GPIO_AF12_SDIO1);
 /* CMD/DAT idle high; CLK remains without a pull. External socket pull-ups
  * remain appropriate for a production board. */
 GPIO_InitTypeDef sd_pins={.Mode=GPIO_MODE_AF_PP,.Pull=GPIO_PULLUP,
  .Speed=GPIO_SPEED_FREQ_VERY_HIGH,.Alternate=GPIO_AF12_SDIO1};
 sd_pins.Pin=GPIO_PIN_8|GPIO_PIN_9|GPIO_PIN_10|GPIO_PIN_11;HAL_GPIO_Init(GPIOC,&sd_pins);
 sd_pins.Pin=GPIO_PIN_2;HAL_GPIO_Init(GPIOD,&sd_pins);
 /* PLL2R was enabled in PeriphCommonClock_Config before CAN startup.
  * Never stop/reconfigure the shared PLL from a logging task. */
 if(!(RCC->PLLCFGR&RCC_PLLCFGR_DIVR2EN))return false;
 __HAL_RCC_SDMMC_CONFIG(RCC_SDMMCCLKSOURCE_PLL2);__HAL_RCC_SDMMC1_CLK_ENABLE();
 uint32_t hz=HAL_RCCEx_GetPeriphCLKFreq(RCC_PERIPHCLK_SDMMC);
 if(hz!=100000000u)return false;
 if(!sd_done)sd_done=osSemaphoreNew(1,0,NULL);
 if(!sd_done)return false;
 HAL_NVIC_SetPriority(SDMMC1_IRQn,6,0);HAL_NVIC_EnableIRQ(SDMMC1_IRQn);
 card.Instance=SDMMC1;card.Init=(SD_InitTypeDef){.ClockEdge=SDMMC_CLOCK_EDGE_RISING,
  .ClockPowerSave=SDMMC_CLOCK_POWER_SAVE_DISABLE,.BusWide=SDMMC_BUS_WIDE_1B,
  .HardwareFlowControl=SDMMC_HARDWARE_FLOW_CONTROL_DISABLE,.ClockDiv=4};
 if(HAL_SD_Init(&card)!=HAL_OK || HAL_SD_ConfigWideBusOperation(&card,SDMMC_BUS_WIDE_4B)!=HAL_OK) {
  last_sd_error=HAL_SD_GetError(&card);last_sd_stage=5u;return false;
 }
 HAL_SD_CardInfoTypeDef info;
 if(HAL_SD_GetCardInfo(&card,&info)!=HAL_OK || info.LogBlockSize!=512u)return false;
 card_bytes=(uint64_t)info.LogBlockNbr*512u;status=0;
 printf("LOG SD: actual=%lu MB; configured nominal=%lu GB; SDMMC 4-bit.\r\n",
  (unsigned long)(card_bytes/1000000u),(unsigned long)A2_LOG_CARD_NOMINAL_GB);
 return true;
}
bool A2_StorageRamInit(void) {
 if(!ram_ready)ram_ready=ram_init();
 return ram_ready;
}
bool A2_StorageCardInit(void) {
 if(status&STA_NOINIT) {
  if(card.Instance!=NULL){(void)HAL_SD_Abort(&card);(void)HAL_SD_DeInit(&card);}
  return sd_init();
 }
 return true;
}
bool A2_StorageBoardInit(void) {return A2_StorageRamInit() && A2_StorageCardInit();}
void A2_StorageInvalidate(void) {
 if(card.Instance!=NULL)(void)HAL_SD_Abort(&card);
 status=STA_NOINIT;
}
uint32_t A2_StorageLastError(void){return last_sd_error;}
uint32_t A2_StorageLastStage(void){return last_sd_stage;}
uint64_t A2_StorageCardBytes(void){return card_bytes;}
void SDMMC1_IRQHandler(void){HAL_SD_IRQHandler(&card);}
void HAL_SD_TxCpltCallback(SD_HandleTypeDef *h){if(h==&card){sd_success=true;osSemaphoreRelease(sd_done);}}
void HAL_SD_RxCpltCallback(SD_HandleTypeDef *h){if(h==&card){sd_success=true;osSemaphoreRelease(sd_done);}}
void HAL_SD_ErrorCallback(SD_HandleTypeDef *h){if(h==&card){last_sd_error=HAL_SD_GetError(h);last_sd_stage=3u;sd_success=false;osSemaphoreRelease(sd_done);}}
static bool transfer(bool write,uint32_t sector,uint32_t count) {
 while(osSemaphoreAcquire(sd_done,0)==osOK){}
 sd_success=false;
 if(!write)SCB_InvalidateDCache_by_Addr((uint32_t*)bounce,count*512u);
 else SCB_CleanDCache_by_Addr((uint32_t*)bounce,count*512u);
 HAL_StatusTypeDef r=write?HAL_SD_WriteBlocks_DMA(&card,bounce,sector,count):HAL_SD_ReadBlocks_DMA(&card,bounce,sector,count);
 osStatus_t waited=r==HAL_OK?osSemaphoreAcquire(sd_done,A2_LOG_SD_TIMEOUT_MS):osError;
 if(r!=HAL_OK || waited!=osOK || !sd_success) {
  last_sd_error=HAL_SD_GetError(&card);
  if(r!=HAL_OK)last_sd_stage=1u;else if(waited!=osOK)last_sd_stage=2u;else last_sd_stage=3u;
  (void)HAL_SD_Abort(&card);status=STA_NOINIT;return false;
 }
 if(!write)SCB_InvalidateDCache_by_Addr((uint32_t*)bounce,count*512u);
 uint32_t start=HAL_GetTick();
 while(HAL_SD_GetCardState(&card)!=HAL_SD_CARD_TRANSFER) {
  if(HAL_GetTick()-start>=A2_LOG_SD_TIMEOUT_MS){last_sd_error=HAL_SD_GetError(&card);last_sd_stage=4u;status=STA_NOINIT;return false;}
  osDelay(1);
 }
 return true;
}
DSTATUS disk_initialize(BYTE drive){if(drive)return STA_NOINIT;return A2_StorageCardInit()?0:STA_NOINIT;}
DSTATUS disk_status(BYTE drive){return drive?STA_NOINIT:status;}
DRESULT disk_read(BYTE drive,BYTE *data,LBA_t sector,UINT count) {
 if(drive || !count || sector>UINT32_MAX || count-1u>UINT32_MAX-sector ||
    sector+count>card_bytes/512u)return RES_PARERR;
 if(status)return RES_NOTRDY;
 while(count){UINT n=count>A2_LOG_SD_IO_BYTES/512u?A2_LOG_SD_IO_BYTES/512u:count;
  if(!transfer(false,(uint32_t)sector,n))return RES_ERROR;
  memcpy(data,bounce,n*512u);data+=n*512u;sector+=n;count-=n;}
 return RES_OK;
}
DRESULT disk_write(BYTE drive,const BYTE *data,LBA_t sector,UINT count) {
 if(drive || !count || sector>UINT32_MAX || count-1u>UINT32_MAX-sector ||
    sector+count>card_bytes/512u)return RES_PARERR;
 if(status)return RES_NOTRDY;
 while(count){UINT n=count>A2_LOG_SD_IO_BYTES/512u?A2_LOG_SD_IO_BYTES/512u:count;
  memcpy(bounce,data,n*512u);if(!transfer(true,(uint32_t)sector,n))return RES_ERROR;
  data+=n*512u;sector+=n;count-=n;}
 return RES_OK;
}
DRESULT disk_ioctl(BYTE drive,BYTE cmd,void *buffer) {
 if(drive)return RES_PARERR;
 if(status)return RES_NOTRDY;
 switch(cmd) {
  case CTRL_SYNC:return HAL_SD_GetCardState(&card)==HAL_SD_CARD_TRANSFER?RES_OK:RES_ERROR;
  case GET_SECTOR_COUNT:*(LBA_t*)buffer=(LBA_t)(card_bytes/512u);return RES_OK;
  case GET_SECTOR_SIZE:*(WORD*)buffer=512;return RES_OK;
  case GET_BLOCK_SIZE:*(DWORD*)buffer=1;return RES_OK;
  default:return RES_PARERR;
 }
}
