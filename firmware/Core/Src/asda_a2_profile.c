#include "asda_a2_profile.h"
#include <limits.h>
#include <stddef.h>
#include <math.h>

bool A2_SineAmplitude(int32_t counts_per_rev,int32_t amplitude_mdeg,int32_t *out) {
    if(counts_per_rev<=0 || amplitude_mdeg<0 || out==NULL)return false;
    int64_t scaled=(int64_t)counts_per_rev*amplitude_mdeg;
    int64_t amplitude=(scaled+180000LL)/360000LL;
    if(amplitude>INT32_MAX)return false;
    *out=(int32_t)amplitude;return true;
}
bool A2_BuildSine(A2_Waypoint *points,uint32_t count,int32_t origin,int32_t amplitude,uint32_t cycles) {
    if(points==NULL || count<2u || cycles==0u || amplitude<0)return false;
    uint32_t intervals=count-1u;
    if(intervals%cycles || intervals/cycles<20u)return false;
    if((int64_t)origin+amplitude>INT32_MAX || (int64_t)origin-amplitude<INT32_MIN)return false;
    for(uint32_t i=0;i<count;++i) {
        float phase=(2.0f*3.14159265358979323846f*(float)cycles*(float)i)/(float)intervals;
        float offset_f=(float)amplitude*sinf(phase);
        int64_t offset=(int64_t)(offset_f>=0.0f?offset_f+0.5f:offset_f-0.5f);
        int64_t q=(int64_t)origin+offset;
        if(q>INT32_MAX || q<INT32_MIN)return false;
        points[i].position=(int32_t)q;
        points[i].difference=0; /* Preserve the working interface-B 60C0=-2. */
    }
    points[0].position=origin;points[count-1u].position=origin;
    return true;
}
