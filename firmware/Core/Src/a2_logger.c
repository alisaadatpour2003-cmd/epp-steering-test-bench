#include "a2_logger.h"
#include "a2_storage_board.h"
#include "asda_a2_task.h"
#include "stm32h7xx_hal.h"
#include "cmsis_os2.h"
#include "ff.h"
#include "lwip/sockets.h"
#include "lwip/inet.h"
#include "ethernetif.h"
_Static_assert(LWIP_NETIF_TX_SINGLE_PBUF == 1, "UDP V2 requires lwIP socket payload copies");
#define A2_UDP_TX_DIAG_FLAGS 0x0201u
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <errno.h>

enum {LOG_BOOT,LOG_IDLE,LOG_START,LOG_ACTIVE,LOG_END};
static _Atomic unsigned state,network_ready,network_flags,network_ip;
static _Atomic bool live_busy,uploader_busy,ram_available,media_online,file_open_status,saved;
static _Atomic uint32_t archive_dropped,live_dropped,udp_packets,udp_errors,network_offline;
static _Atomic int udp_errno;
static _Atomic uint32_t storage_errors,storage_attempts,persisted_records,first_stage,first_fs,first_hal,first_hw_stage,last_stage,last_fs;
static A2_LogRing archive,live;
static A2_LogRecord live_storage[A2_LOG_LIVE_RECORDS];
static FATFS filesystem;
static FIL output;
static A2_LogHeader header;
static A2_LogFooter footer;
static uint32_t next_id=1,records,records_crc,last_feedback,first_us,last_us;
static _Atomic uint32_t capture_sequence,current_file_id;
static bool capture_started,mounted,file_open;
static A2_LogRecord write_block[A2_LOG_SD_IO_BYTES/32u] __attribute__((aligned(32)));
static char temporary[32],completed[32];
static uint32_t next_retry,last_sync,last_write;

enum {IO_MOUNT=1,IO_SCAN,IO_SPACE,IO_OPEN,IO_HEADER,IO_WRITE,IO_SYNC,IO_FOOTER,IO_CLOSE,IO_RENAME};
static void note_error(uint32_t stage,FRESULT fs) {
 atomic_fetch_add(&storage_errors,1);atomic_store(&last_stage,stage);atomic_store(&last_fs,(uint32_t)fs);
 if(!atomic_load_explicit(&first_stage,memory_order_acquire)) {
  atomic_store(&first_fs,(uint32_t)fs);atomic_store(&first_hal,A2_StorageLastError());
  atomic_store(&first_hw_stage,A2_StorageLastStage());atomic_store_explicit(&first_stage,stage,memory_order_release);
 }
}
static void retry_storage(uint32_t stage,FRESULT fs) {
 note_error(stage,fs);
 /* Preserve the failed TMP; retries start a NEW file from immutable RAM sample
  * zero. Never append after an ambiguous partial write, or erase old tests. */
 A2_StorageInvalidate();
 if(file_open)(void)f_close(&output);
 file_open=false;atomic_store(&file_open_status,false);mounted=false;atomic_store(&media_online,false);
 (void)f_mount(NULL,"0:",0);records=0;records_crc=0;atomic_store(&persisted_records,0);
 next_retry=HAL_GetTick()+A2_LOG_RETRY_STORAGE_MS;
}
static bool put_exact(const void *data,UINT length,uint32_t stage) {
 UINT written=0;FRESULT fs=f_write(&output,data,length,&written);
 if(fs!=FR_OK || written!=length){retry_storage(stage,fs==FR_OK?FR_DISK_ERR:fs);return false;}
 return true;
}
static bool mount_storage(void) {
 if(!A2_StorageCardInit()){note_error(IO_MOUNT,FR_NOT_READY);return false;}
 FRESULT fs=f_mount(&filesystem,"0:",1);
 if(fs!=FR_OK){note_error(IO_MOUNT,fs);return false;}
 fs=f_mkdir("0:/LOG");if(fs!=FR_OK && fs!=FR_EXIST){note_error(IO_MOUNT,fs);return false;}
 DIR d;FILINFO info;fs=f_opendir(&d,"0:/LOG");if(fs!=FR_OK){note_error(IO_SCAN,fs);return false;}
 next_id=1;
 for(;;) {
  fs=f_readdir(&d,&info);if(fs!=FR_OK || !info.fname[0])break;
  unsigned long id=0;char suffix[8]={0};
  if(sscanf(info.fname,"%8lx.%7s",&id,suffix)==2 && id>=next_id) {
   if(id>=UINT32_MAX){fs=FR_DENIED;break;}next_id=(uint32_t)id+1u;
  }
 }
 (void)f_closedir(&d);if(fs!=FR_OK){note_error(IO_SCAN,fs);return false;}
 mounted=true;atomic_store(&media_online,true);return true;
}
static bool begin_file(void) {
 DWORD free_clusters=0;FATFS *fs=NULL;FRESULT result=f_getfree("0:",&free_clusters,&fs);
 if(result!=FR_OK){retry_storage(IO_SPACE,result);return false;}
 uint64_t free_bytes=(uint64_t)free_clusters*fs->csize*512u;
 uint64_t required=((uint64_t)header.requested_ms+10000u)*1000u/header.cycle_us*32u+576u;
 if(!next_id || free_bytes<required+(uint64_t)A2_LOG_MIN_FREE_MB*1000000u) {
  retry_storage(IO_SPACE,FR_DENIED);return false;
 }
 uint32_t storage_id=next_id++;atomic_store(&current_file_id,storage_id); /* File identity; header/UDP test_id is stable across retries. */
 snprintf(temporary,sizeof(temporary),"0:/LOG/%08lX.TMP",(unsigned long)storage_id);
 snprintf(completed,sizeof(completed),"0:/LOG/%08lX.A2L",(unsigned long)storage_id);
 result=f_open(&output,temporary,FA_CREATE_NEW|FA_WRITE);
 if(result!=FR_OK){retry_storage(IO_OPEN,result);return false;}
 file_open=true;atomic_store(&file_open_status,true);atomic_fetch_add(&storage_attempts,1);
 records=0;records_crc=0;atomic_store(&persisted_records,0);
 if(!put_exact(&header,sizeof(header),IO_HEADER))return false;
 result=f_sync(&output);if(result!=FR_OK){retry_storage(IO_HEADER,result);return false;}
 last_sync=last_write=HAL_GetTick();return true;
}
/* Called only by the SD task. No operation here is on the 1 kHz IRQ path. */
static void storage_step(void) {
 unsigned s=atomic_load_explicit(&state,memory_order_acquire);
 if(atomic_load(&uploader_busy))return;
 if(s==LOG_IDLE && !mounted) {
  if((int32_t)(HAL_GetTick()-next_retry)>=0 && !mount_storage()) {
   A2_StorageInvalidate();(void)f_mount(NULL,"0:",0);next_retry=HAL_GetTick()+A2_LOG_RETRY_STORAGE_MS;
  }
  return;
 }
 if(s!=LOG_ACTIVE && s!=LOG_END)return;
 if(!mounted) {
  if((int32_t)(HAL_GetTick()-next_retry)<0)return;
  if(!mount_storage()) {
   A2_StorageInvalidate();(void)f_mount(NULL,"0:",0);
   next_retry=HAL_GetTick()+A2_LOG_RETRY_STORAGE_MS;return;
  }
 }
 if(!file_open && !begin_file())return;
 uint32_t available=A2_RingAvailable(&archive);
 uint32_t n=available>=records?available-records:0;
 if(n>=A2_LOG_SD_IO_BYTES/32u || s==LOG_END || HAL_GetTick()-last_write>=128u)
  n=A2_ArchivePeek(&archive,records,write_block,A2_LOG_SD_IO_BYTES/32u);
 else n=0;
 if(n) {
  if(!put_exact(write_block,n*32u,IO_WRITE))return;
  records_crc=A2_LogCrc32(records_crc,write_block,n*32u);records+=n;
  atomic_store(&persisted_records,records);last_write=HAL_GetTick();
 }
 if(s==LOG_ACTIVE && HAL_GetTick()-last_sync>=A2_LOG_SYNC_INTERVAL_MS) {
  FRESULT fs=f_sync(&output);if(fs!=FR_OK){retry_storage(IO_SYNC,fs);return;}last_sync=HAL_GetTick();
 }
 if(s==LOG_END && records==A2_RingAvailable(&archive)) {
  memcpy(footer.magic,"A2EN",4);footer.version=1;footer.footer_bytes=sizeof(footer);
  footer.test_id=header.test_id;footer.records=records;footer.duration_us=capture_started?last_us-first_us:0;
  footer.archive_dropped=atomic_load(&archive_dropped);footer.live_dropped=atomic_load(&live_dropped);
  footer.records_crc=records_crc;footer.header_crc=header.crc;
  footer.reserved[0]=atomic_load(&storage_errors);footer.reserved[1]=atomic_load(&storage_attempts);footer.reserved[2]=atomic_load(&first_stage);
  footer.crc=A2_LogCrc32(0,&footer,sizeof(footer)-4u);
  if(!put_exact(&footer,sizeof(footer),IO_FOOTER))return;
  FRESULT fs=f_sync(&output);if(fs!=FR_OK){retry_storage(IO_FOOTER,fs);return;}
  fs=f_close(&output);file_open=false;atomic_store(&file_open_status,false);
  if(fs!=FR_OK){retry_storage(IO_CLOSE,fs);return;}
  fs=f_rename(temporary,completed);if(fs!=FR_OK){retry_storage(IO_RENAME,fs);return;}
  atomic_store(&saved,true);atomic_store_explicit(&state,LOG_IDLE,memory_order_release);
  /* Journal remains intact until an explicit next Begin; no UART in this task. */
 }
}
void A2_LoggerTask(void *arg) {
 (void)arg;A2_RingInit(&live,live_storage,A2_LOG_LIVE_RECORDS);
 bool ready=A2_StorageRamInit();atomic_store(&ram_available,ready);
 A2_RingInit(&archive,ready?(A2_LogRecord*)A2_LOG_SDRAM_ADDRESS:NULL,ready?A2_LOG_RING_RECORDS:0);
 atomic_store_explicit(&state,LOG_IDLE,memory_order_release);
 for(;;) {
  if(atomic_load_explicit(&state,memory_order_acquire)==LOG_START)
   atomic_store_explicit(&state,LOG_ACTIVE,memory_order_release);
  storage_step();osDelay(1);
 }
}
void A2_LoggerNetworkReady(void){atomic_store_explicit(&network_ready,1,memory_order_release);}
void A2_LoggerNetworkState(bool up,bool link,uint32_t ip) {
 atomic_store(&network_ip,ip);atomic_store(&network_flags,(up?1u:0u)|(link?2u:0u));
}
bool A2_LoggerBegin(uint32_t cycle_us,uint32_t requested_ms,bool sine) {
 if(!A2_LOG_ENABLED)return true;
 if(!cycle_us || !requested_ms)return false;
 uint32_t start=HAL_GetTick();
 while(atomic_load(&state)!=LOG_IDLE || A2_RingAvailable(&live) || atomic_load(&live_busy)) {
  if(HAL_GetTick()-start>15000u)return false;
  osDelay(1);
 }
 memset(&header,0,sizeof(header));memcpy(header.magic,"A2LG",4);
 header.version=1;header.header_bytes=sizeof(header);header.cycle_us=cycle_us;
 header.requested_ms=requested_ms;header.record_bytes=sizeof(A2_LogRecord);
 header.uid[0]=HAL_GetUIDw0();header.uid[1]=HAL_GetUIDw1();header.uid[2]=HAL_GetUIDw2();
 /* Stable session token before SD is available; filenames use separately
  * scanned monotonic IDs. PC live files also include a receive-time suffix. */
 header.test_id=atomic_load(&media_online)?next_id:(HAL_GetTick()^DWT->CYCCNT^header.uid[0]^(header.uid[1]<<1));if(!header.test_id)header.test_id=1;
 header.counts_per_rev=(uint32_t)A2_COUNTS_PER_REV;
 header.amplitude_mdeg=sine?(int32_t)A2_SINE_AMPLITUDE_MDEG:0;
 header.sine_period_ms=sine?A2_SINE_PERIOD_MS:0;header.flags=sine?1u:0u;
 snprintf(header.motor_id,sizeof(header.motor_id),"%s",A2_LOG_MOTOR_ID);
 header.crc=A2_LogCrc32(0,&header,sizeof(header)-4u);memset(&footer,0,sizeof(footer));
 A2_RingInit(&archive,archive.data,archive.capacity);
 records=0;records_crc=0;last_feedback=0;first_us=last_us=capture_sequence=0;capture_started=false;
 atomic_store(&archive_dropped,0);atomic_store(&live_dropped,0);atomic_store(&storage_errors,0);
 atomic_store(&storage_attempts,0);atomic_store(&persisted_records,0);atomic_store(&saved,false);
 atomic_store(&first_stage,0);atomic_store(&first_fs,0);atomic_store(&first_hal,0);atomic_store(&first_hw_stage,0);
 next_retry=HAL_GetTick();
 atomic_store_explicit(&state,LOG_START,memory_order_release);
 while(atomic_load_explicit(&state,memory_order_acquire)==LOG_START)osDelay(1);
 return atomic_load(&state)==LOG_ACTIVE;
}
bool A2_LoggerHealthy(void){return !A2_LOG_ENABLED || (atomic_load(&ram_available) && !atomic_load(&archive_dropped));}
bool A2_LoggerCapture(uint32_t us,int32_t target,int32_t actual,uint16_t sw,
 uint16_t error,uint16_t cw,bool trajectory,uint32_t fault,uint32_t events,uint32_t feedback) {
 if(!A2_LOG_ENABLED)return true;
 if(atomic_load_explicit(&state,memory_order_acquire)!=LOG_ACTIVE)return false;
 if(!capture_started){first_us=us;capture_started=true;}
 A2_LogRecord r={.sequence=capture_sequence++,.time_us=us-first_us,.target=target,.actual=actual,
  .sw=sw,.error=error,.cw=cw,.flags=A2_LOG_NEXT_SYNC_COMMAND,
  .link_events=events,.feedback_sequence=feedback};
 if(feedback!=last_feedback)r.flags|=A2_LOG_NEW_FEEDBACK;
 if(trajectory)r.flags|=A2_LOG_TRAJECTORY;
 if(fault)r.flags|=A2_LOG_FAULT;
 if(!atomic_load(&media_online))r.flags|=A2_LOG_STORAGE_WARNING;
 last_feedback=feedback;
 bool archived=A2_RingPush(&archive,&r);
 if(!archived)atomic_fetch_add(&archive_dropped,1);else last_us=us;
 /* Live delivery is independent even when archive memory is full/unavailable. */
 if(!A2_RingPush(&live,&r))atomic_fetch_add(&live_dropped,1);
 return archived;
}
void A2_LoggerEnd(uint32_t fault,uint32_t reason,uint32_t events) {
 if(!A2_LOG_ENABLED)return;
 if(atomic_load(&state)==LOG_ACTIVE) {
  footer.fault=fault;footer.reason=reason;footer.link_events=events;
  atomic_store_explicit(&state,LOG_END,memory_order_release);
 }
 /* SD task continues retry/drain after motion ends. Never wait here for media. */
}
void A2_LoggerPrintStatus(void) {
 uint32_t ip=atomic_load(&network_ip),flags=atomic_load(&network_flags);
 printf("  REC: state=%u RAM=%u file=%08lX captured=%lu SD=%lu pending=%u saved=%u archive-drop=%lu live-drop=%lu io-errors=%lu attempts=%lu\r\n",
  atomic_load(&state),(unsigned)atomic_load(&ram_available),(unsigned long)atomic_load(&current_file_id),(unsigned long)capture_sequence,
  (unsigned long)atomic_load(&persisted_records),(unsigned)(atomic_load(&state)==LOG_END),
  (unsigned)atomic_load(&saved),(unsigned long)atomic_load(&archive_dropped),(unsigned long)atomic_load(&live_dropped),
  (unsigned long)atomic_load(&storage_errors),(unsigned long)atomic_load(&storage_attempts));
 printf("  NET: initialized=%u up=%u link=%u local=%u.%u.%u.%u peer=%s UDP-packets=%lu errors=%lu offline=%lu errno=%d\r\n",
  atomic_load(&network_ready),(unsigned)(flags&1u),(unsigned)((flags>>1)&1u),
  (unsigned)(ip&255u),(unsigned)((ip>>8)&255u),(unsigned)((ip>>16)&255u),(unsigned)((ip>>24)&255u),A2_LOG_PC_IP,
  (unsigned long)atomic_load(&udp_packets),(unsigned long)atomic_load(&udp_errors),(unsigned long)atomic_load(&network_offline),atomic_load(&udp_errno));
 if(atomic_load_explicit(&first_stage,memory_order_acquire))
  printf("  REC FIRST: stage=%lu FatFs=%lu HAL_SD=%08lX HW-stage=%lu; retrying, control unaffected.\r\n",
   (unsigned long)atomic_load(&first_stage),(unsigned long)atomic_load(&first_fs),
   (unsigned long)atomic_load(&first_hal),(unsigned long)atomic_load(&first_hw_stage));
}
void A2_LiveTask(void *arg) {
 (void)arg;int sock=-1;uint32_t packet=0,last_flush=0;
 printf("UDP TX BUILD=A2UDP-20261018-V2 sockets-copy=%u eth-rev=%08lX flags=%04X\r\n",
  (unsigned)LWIP_NETIF_TX_SINGLE_PBUF,(unsigned long)A2_EthernetTxRevision(),A2_UDP_TX_DIAG_FLAGS);
 static struct {A2_UdpHeader h;A2_LogRecord samples[A2_LOG_UDP_BATCH];} datagram;
 for(;;) {
  unsigned st=atomic_load_explicit(&state,memory_order_acquire);
  if(st!=LOG_BOOT && st!=LOG_START && A2_RingAvailable(&live) &&
     (A2_RingAvailable(&live)>=A2_LOG_UDP_BATCH || st!=LOG_ACTIVE || HAL_GetTick()-last_flush>=20u)) {
   atomic_store(&live_busy,true);
   uint32_t n=A2_RingPeek(&live,datagram.samples,A2_LOG_UDP_BATCH);
   memset(&datagram.h,0,sizeof(datagram.h));memcpy(datagram.h.magic,"A2UD",4);
   datagram.h.version=1;datagram.h.record_bytes=32;memcpy(datagram.h.uid,header.uid,sizeof(header.uid));
   datagram.h.test_id=header.test_id;datagram.h.packet_sequence=packet++;
   datagram.h.first_sequence=datagram.samples[0].sequence;datagram.h.count=(uint16_t)n;
   datagram.h.flags=A2_UDP_TX_DIAG_FLAGS;
   datagram.h.payload_crc=A2_LogCrc32(0,datagram.samples,n*32u);
   bool sent=false;
   if(atomic_load_explicit(&network_ready,memory_order_acquire) && atomic_load(&network_flags)==3u) {
    if(sock<0){sock=lwip_socket(AF_INET,SOCK_DGRAM,0);if(sock>=0)lwip_fcntl(sock,F_SETFL,O_NONBLOCK);}
    struct sockaddr_in pc={.sin_family=AF_INET,.sin_port=htons(A2_LOG_UDP_PORT)};pc.sin_addr.s_addr=inet_addr(A2_LOG_PC_IP);
    int result=sock<0?-1:lwip_sendto(sock,&datagram,sizeof(datagram.h)+n*32u,MSG_DONTWAIT,(struct sockaddr*)&pc,sizeof(pc));
    sent=result==(int)(sizeof(datagram.h)+n*32u);
    if(sent)atomic_fetch_add(&udp_packets,1);
    else {atomic_store(&udp_errno,errno);atomic_fetch_add(&udp_errors,1);if(sock>=0){lwip_close(sock);sock=-1;}}
   } else atomic_fetch_add(&network_offline,n);
   if(!sent)atomic_fetch_add(&live_dropped,n);
   A2_RingConsume(&live,n);last_flush=HAL_GetTick();atomic_store(&live_busy,false);
  }
  osDelay(1);
 }
}
static bool write_exact(FIL *f,const void *p,UINT n) {UINT done=0;return f_write(f,p,n,&done)==FR_OK && done==n;}
static bool send_all(int sock,const void *data,size_t length) {
 const uint8_t *p=data;
 while(length) {
  if(atomic_load(&state)!=LOG_IDLE)return false;
  int n=lwip_send(sock,p,length,0);if(n<=0)return false;p+=n;length-=(size_t)n;
 }
 return true;
}
static int connect_pc(void) {
 int s=lwip_socket(AF_INET,SOCK_STREAM,0);if(s<0)return -1;
 lwip_fcntl(s,F_SETFL,O_NONBLOCK);
 struct sockaddr_in pc={.sin_family=AF_INET,.sin_port=htons(A2_LOG_TCP_PORT)};
 pc.sin_addr.s_addr=inet_addr(A2_LOG_PC_IP);
 int r=lwip_connect(s,(struct sockaddr*)&pc,sizeof(pc));
 if(r<0) {
  fd_set writes;FD_ZERO(&writes);FD_SET(s,&writes);struct timeval t={1,0};
  int err=0;socklen_t size=sizeof(err);
  if(lwip_select(s+1,NULL,&writes,NULL,&t)<=0 || lwip_getsockopt(s,SOL_SOCKET,SO_ERROR,&err,&size)!=0 || err) {
   lwip_close(s);return -1;
  }
 }
 lwip_fcntl(s,F_SETFL,0);struct timeval t={1,0};
 lwip_setsockopt(s,SOL_SOCKET,SO_SNDTIMEO,&t,sizeof(t));lwip_setsockopt(s,SOL_SOCKET,SO_RCVTIMEO,&t,sizeof(t));
 return s;
}
static bool uploaded(const char *path,uint32_t id,uint64_t bytes) {
 char marker[40];snprintf(marker,sizeof(marker),"%s.ACK",path);FIL f;A2_TcpAck a;UINT n=0;
 if(f_open(&f,marker,FA_READ)!=FR_OK)return false;
 bool ok=f_read(&f,&a,sizeof(a),&n)==FR_OK && n==sizeof(a) && !memcmp(a.magic,"A2OK",4) &&
  a.test_id==id && a.bytes==bytes && a.status==0;
 f_close(&f);return ok;
}
static bool upload_file(const char *path) {
 FIL f;UINT n=0;static uint8_t block[4096];A2_LogHeader fh;
 if(f_open(&f,path,FA_READ)!=FR_OK)return false;
 uint64_t bytes=f_size(&f);uint32_t crc=0;
 if(f_read(&f,&fh,sizeof(fh),&n)!=FR_OK || n!=sizeof(fh) || memcmp(fh.magic,"A2LG",4) ||
    A2_LogCrc32(0,&fh,sizeof(fh)-4u)!=fh.crc){f_close(&f);return false;}
 if(f_lseek(&f,0)!=FR_OK){f_close(&f);return false;}
 do {
  if(atomic_load(&state)!=LOG_IDLE || f_read(&f,block,sizeof(block),&n)!=FR_OK){f_close(&f);return false;}
  crc=A2_LogCrc32(crc,block,n);osDelay(1);
 } while(n);
 if(f_lseek(&f,0)!=FR_OK){f_close(&f);return false;}
 int sock=connect_pc();if(sock<0){f_close(&f);return false;}
 A2_TcpHeader h={0};memcpy(h.magic,"A2FT",4);h.version=1;memcpy(h.uid,fh.uid,sizeof(h.uid));
 h.test_id=fh.test_id;h.bytes=bytes;h.file_crc=crc;h.header_crc=A2_LogCrc32(0,&h,sizeof(h));
 bool ok=send_all(sock,&h,sizeof(h));
 while(ok) {
  if(f_read(&f,block,sizeof(block),&n)!=FR_OK){ok=false;break;}
  if(!n)break;
  ok=send_all(sock,block,n);osDelay(1);
 }
 f_close(&f);A2_TcpAck ack={0};size_t got=0;
 struct timeval ack_timeout={A2_LOG_TCP_ACK_TIMEOUT_MS/1000u,(A2_LOG_TCP_ACK_TIMEOUT_MS%1000u)*1000u};
 lwip_setsockopt(sock,SOL_SOCKET,SO_RCVTIMEO,&ack_timeout,sizeof(ack_timeout));
 while(ok && got<sizeof(ack)) {
  int received=lwip_recv(sock,((uint8_t*)&ack)+got,sizeof(ack)-got,0);
  if(received<=0){ok=false;break;}got+=(size_t)received;
 }
 lwip_close(sock);
 ok=ok && !memcmp(ack.magic,"A2OK",4) && ack.test_id==fh.test_id && ack.bytes==bytes && ack.file_crc==crc && ack.status==0;
 if(ok) {
  char marker[40];snprintf(marker,sizeof(marker),"%s.ACK",path);
  if(f_open(&f,marker,FA_CREATE_ALWAYS|FA_WRITE)==FR_OK) {
   bool saved=write_exact(&f,&ack,sizeof(ack)) && f_sync(&f)==FR_OK;
   if(f_close(&f)!=FR_OK)saved=false;
   if(saved)printf("LOG TCP: PC saved %s; original SD file retained.\r\n",path);
   return saved;
  }
 }
 return false;
}
void A2_UploadTask(void *arg) {
 (void)arg;
 for(;;) {
  if(atomic_load(&state)==LOG_IDLE && atomic_load(&media_online) && atomic_load_explicit(&network_ready,memory_order_acquire) && atomic_load(&network_flags)==3u) {
   atomic_store(&uploader_busy,true);
   DIR d;FILINFO info;
   if(atomic_load(&state)==LOG_IDLE && f_opendir(&d,"0:/LOG")==FR_OK) {
    while(atomic_load(&state)==LOG_IDLE && f_readdir(&d,&info)==FR_OK && info.fname[0]) {
     const char *dot=strrchr(info.fname,'.');
     if(dot && !strcmp(dot,".A2L")) {
      char path[32];snprintf(path,sizeof(path),"0:/LOG/%.12s",info.fname);
      FIL identify;A2_LogHeader h;UINT got=0;uint32_t id=0;
      if(f_open(&identify,path,FA_READ)==FR_OK) {
       if(f_read(&identify,&h,sizeof(h),&got)==FR_OK && got==sizeof(h))id=h.test_id;
       (void)f_close(&identify);
      }
      if(!id || (!uploaded(path,id,info.fsize) && !upload_file(path)))break;
     }
    }
    f_closedir(&d);
   }
   atomic_store(&uploader_busy,false);
  }
  osDelay(A2_LOG_RETRY_MS);
 }
}
