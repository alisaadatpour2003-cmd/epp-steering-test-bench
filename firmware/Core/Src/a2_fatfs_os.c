#include "ff.h"
#include "cmsis_os2.h"
static osMutexId_t locks[FF_VOLUMES+1];
int ff_mutex_create(int vol) {
 const osMutexAttr_t attr={.name="fatfs",.attr_bits=osMutexPrioInherit};
 if(vol<0 || vol>FF_VOLUMES)return 0;
 if(!locks[vol])locks[vol]=osMutexNew(&attr);
 return locks[vol]!=NULL;
}
void ff_mutex_delete(int vol) {if(vol>=0 && vol<=FF_VOLUMES && locks[vol]){osMutexDelete(locks[vol]);locks[vol]=NULL;}}
int ff_mutex_take(int vol) {return vol>=0 && vol<=FF_VOLUMES && osMutexAcquire(locks[vol],FF_FS_TIMEOUT)==osOK;}
void ff_mutex_give(int vol) {if(vol>=0 && vol<=FF_VOLUMES)osMutexRelease(locks[vol]);}
