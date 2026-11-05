#!/usr/bin/env python3
"""Production recorder on real FatFs virtual media, accelerated five-minute sine.
No physical motor/card timing is claimed. Tests replay after ambiguous writes.
"""
from pathlib import Path
import contextlib,importlib.util,io,os,shutil,subprocess,tempfile,csv
ROOT=Path(__file__).resolve().parents[1]
def function(s,name):
 a=s.index(name+'(');a=s.rfind('\n',0,a)+1;b=s.index('{',a)+1;d=1
 while d:d+=(s[b]=='{')-(s[b]=='}');b+=1
 return s[a:b]+'\n'
s=(ROOT/'Core/Src/a2_logger.c').read_text()
# No recorder branch may ask the motion controller to stop.
assert 'ASDA_A2_RequestStop(' not in s
app=(ROOT/'Core/Src/asda_a2_task.c').read_text()
assert 'A2_CycleFault(&cycle,A2_FAULT_LOG)' not in app
assert 'A2_LOG_REQUIRED &&' not in app
storage=(ROOT/'Tests/test_log_storage.c').read_text().split('static void exact(')[0]
storage=storage.replace('static bool inject_error;','static bool inject_error,media_missing,inject_sync;')
storage=storage.replace('if(v || sector+n>sectors)return RES_PARERR;','if(media_missing)return RES_NOTRDY;\n if(v || sector+n>sectors)return RES_PARERR;')
storage=storage.replace('if(inject_error)return RES_ERROR;','if(inject_error || media_missing)return RES_ERROR;')
globals=s[s.index('enum {LOG_BOOT'):s.index('static void note_error(')]
fixture=r'''
#include "a2_logger_config.h"
#include "asda_a2_task.h"
#include "asda_a2_profile.h"
static uint32_t fake_ms;
static struct {uint32_t CYCCNT;} dwt;
#define DWT (&dwt)
static uint32_t HAL_GetTick(void){return fake_ms;}
static uint32_t HAL_GetUIDw0(void){return 0x12345678u;}
static uint32_t HAL_GetUIDw1(void){return 0x87654321u;}
static uint32_t HAL_GetUIDw2(void){return 0xDEADBEEFu;}
static bool A2_StorageCardInit(void){return !media_missing;}
static void A2_StorageInvalidate(void){}
static uint32_t A2_StorageLastError(void){return 0x20;}
static uint32_t A2_StorageLastStage(void){return 3;}
static void osDelay(uint32_t ms);
static FRESULT recorder_sync(FIL *f){return (inject_sync || media_missing)?FR_DISK_ERR:f_sync(f);}
#define f_sync recorder_sync
'''
bodies=''.join(function(s,n) for n in ['note_error','retry_storage','put_exact','mount_storage','begin_file','storage_step','A2_LoggerBegin','A2_LoggerCapture','A2_LoggerEnd'])
test=r'''
static void osDelay(uint32_t ms){fake_ms+=ms;if(atomic_load(&state)==LOG_START)atomic_store(&state,LOG_ACTIVE);}
static void dump_file(const char *dir,unsigned which) {
 FIL f;assert(f_open(&f,completed,FA_READ)==FR_OK);char name[1024];
 snprintf(name,sizeof(name),"%s/case%u.A2L",dir,which);FILE *out=fopen(name,"wb");assert(out);
 BYTE data[4096];UINT n;do {assert(f_read(&f,data,sizeof(data),&n)==FR_OK);assert(fwrite(data,1,n,out)==n);}while(n);
 assert(!fclose(out));assert(f_close(&f)==FR_OK);
}
static void udp_drain(FILE *out) {
 A2_LogRecord rows[20];uint32_t n=A2_RingPeek(&live,rows,20);if(!n)return;
 A2_UdpHeader h={0};memcpy(h.magic,"A2UD",4);h.version=1;h.record_bytes=32;
 memcpy(h.uid,header.uid,sizeof(h.uid));h.test_id=header.test_id;h.first_sequence=rows[0].sequence;h.count=n;
 h.packet_sequence=rows[0].sequence/20;h.payload_crc=A2_LogCrc32(0,rows,n*32);
 uint16_t length=sizeof(h)+n*32;assert(fwrite(&length,2,1,out)==1);
 assert(fwrite(&h,1,sizeof(h),out)==sizeof(h));assert(fwrite(rows,32,n,out)==n);A2_RingConsume(&live,n);
}
int main(int argc,char **argv){assert(argc==2);const char *dir=argv[1];
 A2_LogRecord *journal=calloc(A2_LOG_RING_RECORDS,sizeof(*journal));assert(journal);
 A2_Waypoint *sine=calloc(10001,sizeof(*sine));assert(sine);assert(A2_BuildSine(sine,10001,-4,2666667,1));
 for(unsigned which=1;which<=2;++which) {
  char path[1024];snprintf(path,sizeof(path),"%s/card%u.img",dir,which);
  image=open(path,O_CREAT|O_TRUNC|O_RDWR,0600);assert(image>=0);sectors=128ull*1024*1024/512;
  assert(!ftruncate(image,(off_t)sectors*512));BYTE work[4096];MKFS_PARM opt={.fmt=FM_FAT32|FM_SFD,.au_size=512};
  media_missing=inject_error=inject_sync=false;assert(f_mkfs("0:",&opt,work,sizeof(work))==FR_OK);
  mounted=file_open=false;atomic_store(&media_online,false);atomic_store(&ram_available,true);
  A2_RingInit(&archive,journal,A2_LOG_RING_RECORDS);A2_RingInit(&live,live_storage,A2_LOG_LIVE_RECORDS);
  atomic_store(&state,LOG_IDLE);fake_ms=which==1?10000u:0xFFFFFF00u;dwt.CYCCNT=which*1234567u;
  assert(A2_LoggerBegin(1000,300000,true));assert(atomic_load(&state)==LOG_ACTIVE);
  uint32_t origin=fake_ms;char udpname[1024];snprintf(udpname,sizeof(udpname),"%s/case%u.udp",dir,which);FILE *udp=fopen(udpname,"wb");assert(udp);
  for(uint32_t i=0;i<300001u;++i) {
   fake_ms=origin+i;
   media_missing=which==2 || (i>=150000u && i<190000u);
   inject_error=which==1 && i>=50000u && i<51000u;
   int32_t q=sine[i%10000u].position;
   assert(A2_LoggerCapture(fake_ms*1000u,q,q-4,0x5607,0,15,true,0,i/1000u,i+1));
   if(which==1 && i==100000u){last_sync=fake_ms-1001u;inject_sync=true;}
   storage_step();inject_sync=false;
   if(i%20u==19u)udp_drain(udp);
   assert(atomic_load(&state)==LOG_ACTIVE && !atomic_load(&archive_dropped));
  }
  while(A2_RingAvailable(&live))udp_drain(udp);
  assert(!fclose(udp));
  uint32_t before=fake_ms;A2_LoggerEnd(0,0,300);assert(fake_ms==before && atomic_load(&state)==LOG_END);
  if(which==2){assert(!atomic_load(&saved) && atomic_load(&storage_attempts)==0);storage_step();assert(atomic_load(&state)==LOG_END);}
  /* Footer sync failure must replay a fresh file, not claim completion. */
  media_missing=inject_error=false;
  if(which==1){inject_sync=true;storage_step();inject_sync=false;assert(atomic_load(&state)==LOG_END && !atomic_load(&saved));}
  fake_ms+=A2_LOG_RETRY_STORAGE_MS+1;
  for(unsigned n=0;atomic_load(&state)!=LOG_IDLE && n<10000u;++n){storage_step();++fake_ms;}
  assert(atomic_load(&state)==LOG_IDLE && atomic_load(&saved));
  assert(records==300001 && A2_RingAvailable(&archive)==300001 && atomic_load(&archive.tail)==0);
  assert(atomic_load(&storage_errors)>0 && !atomic_load(&archive_dropped));
  if(which==1){assert(atomic_load(&storage_attempts)>=3);FILINFO info;assert(f_stat("0:/LOG/00000001.TMP",&info)==FR_OK);}
  A2_LogRecord first,last;assert(A2_ArchivePeek(&archive,0,&first,1)==1 && first.sequence==0);
  assert(A2_ArchivePeek(&archive,300000,&last,1)==1 && last.sequence==300000 && last.time_us==300000000);
  dump_file(dir,which);assert(f_mount(NULL,"0:",0)==FR_OK);close(image);unlink(path);
  printf("PASS recorder case %u: 300001 sine samples, 30 periods, immutable RAM + UDP, SD replay, nonblocking End, complete CRC file\n",which);
 }
 /* Journal overflow remains visible and does not stop independent live capture. */
 A2_RingInit(&archive,journal,8);A2_RingInit(&live,live_storage,A2_LOG_LIVE_RECORDS);atomic_store(&archive_dropped,0);
 atomic_store(&state,LOG_ACTIVE);for(unsigned i=0;i<10;++i)A2_LoggerCapture(i*1000,0,0,0x5607,0,15,false,0,0,i);
 assert(atomic_load(&archive_dropped)==2 && A2_RingAvailable(&archive)==8 && A2_RingAvailable(&live)==10 && atomic_load(&state)==LOG_ACTIVE);
 free(sine);free(journal);puts("PASS loss accounting: full journal retains oldest samples, UDP continues, no control stop");
}
'''
spec=importlib.util.spec_from_file_location('receiver',ROOT/'PC/a2_receiver.py');r=importlib.util.module_from_spec(spec);spec.loader.exec_module(r)
with tempfile.TemporaryDirectory(prefix='a2-resilient-') as tmp:
 d=Path(tmp);fat=d/'fatfs';fat.mkdir()
 for name in ['ff.c','ff.h','ffconf.h','diskio.h','ffunicode.c']:shutil.copy2(ROOT/'Middlewares/Third_Party/FatFs/src'/name,fat/name)
 p=fat/'ffconf.h';p.write_text(p.read_text().replace('#define FF_USE_MKFS\t\t0','#define FF_USE_MKFS\t\t1'))
 c=d/'test.c';c.write_text(storage+fixture+globals+bodies+test);exe=d/'test'
 subprocess.run([os.environ.get('CC','gcc'),'-std=gnu11','-O1','-Wall','-Wextra','-Werror','-Wno-unused-function','-Wno-unused-variable','-pthread','-I'+str(fat),'-I'+str(ROOT/'Core/Inc'),str(c),str(ROOT/'Core/Src/a2_log_format.c'),str(ROOT/'Core/Src/asda_a2_profile.c'),str(fat/'ff.c'),str(fat/'ffunicode.c'),'-lm','-o',str(exe)],check=True)
 subprocess.run([str(exe),str(d)],check=True,timeout=90)
 for which in [1,2]:
  info=r.validate_file(d/f'case{which}.A2L');assert info['records']==300001 and info['duration_us']==300000000 and not info['test_failed']
  assert info['storage_error_events']>0
  live=r.LiveCsvRecorder(d/f'pc{which}')
  with (d/f'case{which}.udp').open('rb') as f:
   packets=rows=0
   while size:=f.read(2):
    n=int.from_bytes(size,'little');packet=f.read(n);assert len(packet)==n
    path=live.write(packet);packets+=1;rows+=len(r.decode_udp(packet)[2])
  live.close();assert rows==300001 and packets==15001
  with path.open() as f:
   parsed=csv.reader(f);next(parsed);count=0
   for row in parsed:
    assert int(row[2])==count and int(row[3])==count*1000;count+=1
   assert count==300001
  print(f'PASS PC case {which}: validated full SD file + persisted all 300001 UDP rows (accelerated logical five-minute test)')
