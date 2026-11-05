#define _POSIX_C_SOURCE 200809L
/* Actual FatFs exercised against sparse, temporary virtual cards only. */
#include "ff.h"
#include "diskio.h"
#include "a2_log_format.h"
#include <assert.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
static int image=-1;
static LBA_t sectors;
static bool inject_error;
static pthread_mutex_t mutexes[FF_VOLUMES+1];
int ff_mutex_create(int v){return pthread_mutex_init(&mutexes[v],NULL)==0;}
void ff_mutex_delete(int v){pthread_mutex_destroy(&mutexes[v]);}
int ff_mutex_take(int v){return pthread_mutex_lock(&mutexes[v])==0;}
void ff_mutex_give(int v){pthread_mutex_unlock(&mutexes[v]);}
DSTATUS disk_initialize(BYTE v){return v?STA_NOINIT:0;}
DSTATUS disk_status(BYTE v){return v?STA_NOINIT:0;}
DRESULT disk_read(BYTE v,BYTE *p,LBA_t sector,UINT n){
 if(v || sector+n>sectors)return RES_PARERR;
 return pread(image,p,(size_t)n*512,(off_t)sector*512)==(ssize_t)n*512?RES_OK:RES_ERROR;
}
DRESULT disk_write(BYTE v,const BYTE *p,LBA_t sector,UINT n){
 if(inject_error)return RES_ERROR;
 if(v || sector+n>sectors)return RES_PARERR;
 return pwrite(image,p,(size_t)n*512,(off_t)sector*512)==(ssize_t)n*512?RES_OK:RES_ERROR;
}
DRESULT disk_ioctl(BYTE v,BYTE cmd,void *p){
 if(v)return RES_PARERR;
 switch(cmd){case CTRL_SYNC:return fsync(image)==0?RES_OK:RES_ERROR;
 case GET_SECTOR_COUNT:*(LBA_t*)p=sectors;return RES_OK;
 case GET_SECTOR_SIZE:*(WORD*)p=512;return RES_OK;
 case GET_BLOCK_SIZE:*(DWORD*)p=1;return RES_OK;default:return RES_PARERR;}
}
static void exact(FIL *f,const void *p,UINT n){UINT written;assert(f_write(f,p,n,&written)==FR_OK && written==n);}
static void fixture(const char *directory){
 A2_LogHeader h={0};memcpy(h.magic,"A2LG",4);h.version=1;h.header_bytes=sizeof(h);
 h.uid[0]=0x12345678;h.uid[1]=0x87654321;h.uid[2]=0xDEADBEEF;h.test_id=1;
 h.cycle_us=1000;h.requested_ms=300000;h.record_bytes=32;h.counts_per_rev=32000000;
 strcpy(h.motor_id,"HOST-FATFS-TEST");h.crc=A2_LogCrc32(0,&h,sizeof(h)-4);
 FIL f;assert(f_mkdir("0:/LOG")==FR_OK);assert(f_open(&f,"0:/LOG/00000001.TMP",FA_CREATE_NEW|FA_WRITE)==FR_OK);
 exact(&f,&h,sizeof(h));uint32_t record_crc=0;
 A2_LogRecord block[128];
 for(uint32_t i=0;i<300001;){
  unsigned n=0;while(n<128 && i<300001){block[n++]=(A2_LogRecord){.sequence=i,.time_us=i*1000u,
   .target=-1614,.actual=-1614+(int32_t)(i%3),.sw=0x5607,.cw=15,
   .flags=A2_LOG_NEW_FEEDBACK|A2_LOG_NEXT_SYNC_COMMAND,.link_events=i/100000u,.feedback_sequence=i+1};++i;}
  exact(&f,block,n*sizeof(block[0]));record_crc=A2_LogCrc32(record_crc,block,n*sizeof(block[0]));
 }
 A2_LogFooter t={0};memcpy(t.magic,"A2EN",4);t.version=1;t.footer_bytes=sizeof(t);
 t.test_id=1;t.records=300001;t.duration_us=300000000;t.link_events=3;
 t.records_crc=record_crc;t.header_crc=h.crc;t.crc=A2_LogCrc32(0,&t,sizeof(t)-4);
 exact(&f,&t,sizeof(t));assert(f_sync(&f)==FR_OK);assert(f_close(&f)==FR_OK);
 assert(f_rename("0:/LOG/00000001.TMP","0:/LOG/00000001.A2L")==FR_OK);
 assert(f_open(&f,"0:/LOG/00000001.A2L",FA_CREATE_NEW|FA_WRITE)==FR_EXIST);
 assert(f_open(&f,"0:/LOG/00000001.A2L",FA_READ)==FR_OK);
 char path[1024];snprintf(path,sizeof(path),"%s/fixture.A2L",directory);FILE *out=fopen(path,"wb");assert(out);
 UINT n;uint8_t b[4096];uint32_t crc=0;uint64_t size=0;
 do{assert(f_read(&f,b,sizeof(b),&n)==FR_OK);assert(fwrite(b,1,n,out)==n);crc=A2_LogCrc32(crc,b,n);size+=n;}while(n);
 assert(size==9600608);assert(f_close(&f)==FR_OK);assert(fclose(out)==0);
 /* This is the production ABI, consumed by the Python receiver tests. */
 A2_TcpHeader transfer={0};memcpy(transfer.magic,"A2FT",4);transfer.version=1;
 memcpy(transfer.uid,h.uid,sizeof(h.uid));transfer.test_id=1;transfer.bytes=size;transfer.file_crc=crc;
 transfer.header_crc=A2_LogCrc32(0,&transfer,sizeof(transfer));
 snprintf(path,sizeof(path),"%s/transfer.bin",directory);out=fopen(path,"wb");assert(out);
 assert(fwrite(&transfer,1,sizeof(transfer),out)==sizeof(transfer));fclose(out);
 A2_UdpHeader udp={0};memcpy(udp.magic,"A2UD",4);udp.version=1;udp.record_bytes=32;
 memcpy(udp.uid,h.uid,sizeof(h.uid));udp.test_id=1;udp.count=1;udp.first_sequence=300000;
 block[0].sequence=300000;block[0].time_us=300000000;
 udp.payload_crc=A2_LogCrc32(0,block,32);
 snprintf(path,sizeof(path),"%s/udp.bin",directory);out=fopen(path,"wb");assert(out);
 assert(fwrite(&udp,1,sizeof(udp),out)==sizeof(udp));assert(fwrite(block,1,32,out)==32);fclose(out);
 /* A media write error must never turn a partial TMP into a complete file. */
 assert(f_open(&f,"0:/LOG/00000002.TMP",FA_CREATE_NEW|FA_WRITE)==FR_OK);
 exact(&f,&h,sizeof(h));assert(f_sync(&f)==FR_OK);inject_error=true;
 UINT written=0;assert(f_write(&f,b,sizeof(b),&written)!=FR_OK || written!=sizeof(b));
 (void)f_close(&f);inject_error=false;
 FILINFO info;assert(f_stat("0:/LOG/00000002.A2L",&info)==FR_NO_FILE);
 assert(f_stat("0:/LOG/00000002.TMP",&info)==FR_OK);
}
static A2_LogRing ring;static A2_LogRecord ring_data[64];
static void *producer(void *unused){(void)unused;for(uint32_t i=0;i<1000000;i++){
 A2_LogRecord r={.sequence=i,.time_us=~i,.target=(int32_t)(i^0x55aa55aa)};
 while(!A2_RingPush(&ring,&r)){} }return NULL;}
static void rings(void){
 assert(A2_LogCrc32(0,"123456789",9)==0xcbf43926u);
 uint32_t c=A2_LogCrc32(0,"1234",4);assert(A2_LogCrc32(c,"56789",5)==0xcbf43926u);
 A2_RingInit(&ring,ring_data,64);A2_LogRecord r={0};
 atomic_store(&ring.head,UINT32_MAX-20u);atomic_store(&ring.tail,UINT32_MAX-20u);
 for(unsigned i=0;i<64;i++){r.sequence=i;assert(A2_RingPush(&ring,&r));}
 assert(!A2_RingPush(&ring,&r));A2_LogRecord batch[64];assert(A2_RingPeek(&ring,batch,64)==64);
 for(unsigned i=0;i<64;i++)assert(batch[i].sequence==i);
 A2_RingConsume(&ring,64);assert(!A2_RingAvailable(&ring));
 A2_RingInit(&ring,ring_data,64);pthread_t p;assert(!pthread_create(&p,NULL,producer,NULL));
 for(uint32_t i=0;i<1000000;){uint32_t n=A2_RingPeek(&ring,batch,64);
  for(uint32_t j=0;j<n;j++,i++){assert(batch[j].sequence==i && batch[j].time_us==~i);
   assert(batch[j].target==(int32_t)(i^0x55aa55aa));}A2_RingConsume(&ring,n);}
 pthread_join(p,NULL);assert(!A2_RingAvailable(&ring));
 puts("PASS CRC, full ring/no overwrite, uint32 wrap, 1000000 concurrent records");
}
int main(int argc,char **argv){assert(argc==2);rings();
 const uint64_t sizes[]={128ull*1024*1024,128000000000ull,256000000000ull};
 for(unsigned i=0;i<3;i++){
  char path[1024];snprintf(path,sizeof(path),"%s/card.img",argv[1]);
  image=open(path,O_CREAT|O_TRUNC|O_RDWR,0600);assert(image>=0);sectors=sizes[i]/512;
  assert(!ftruncate(image,(off_t)sectors*512));BYTE work[4096];
  MKFS_PARM opt={.fmt=(i?FM_EXFAT:FM_FAT32)|FM_SFD,.au_size=i?131072:512};
  assert(f_mkfs("0:",&opt,work,sizeof(work))==FR_OK);
  FATFS fs;assert(f_mount(&fs,"0:",1)==FR_OK);assert(fs.fs_type==(i?FS_EXFAT:FS_FAT32));
  fixture(argv[1]);assert(f_mount(NULL,"0:",0)==FR_OK);close(image);unlink(path);
  printf("PASS actual FatFs: %llu byte %s virtual card, 300001 records, injected media error\n",
   (unsigned long long)sizes[i],i?"exFAT":"FAT32");
 }return 0;}
