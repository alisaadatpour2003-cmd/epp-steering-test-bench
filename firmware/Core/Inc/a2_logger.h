#ifndef A2_LOGGER_H
#define A2_LOGGER_H
#include "a2_log_format.h"
#include "a2_logger_config.h"
void A2_LoggerTask(void *);
void A2_LiveTask(void *);
void A2_UploadTask(void *);
void A2_LoggerNetworkReady(void);
void A2_LoggerNetworkState(bool up,bool link,uint32_t ip);
void A2_LoggerPrintStatus(void);
bool A2_LoggerBegin(uint32_t cycle_us,uint32_t requested_ms,bool sine);
void A2_LoggerEnd(uint32_t fault,uint32_t reason,uint32_t link_events);
/* Single writer: the existing native CANopen real-time hook. Never blocks. */
bool A2_LoggerCapture(uint32_t time_us,int32_t target,int32_t actual,
 uint16_t sw,uint16_t error,uint16_t cw,bool trajectory,uint32_t fault,
 uint32_t link_events,uint32_t feedback_sequence);
bool A2_LoggerHealthy(void);
#endif
