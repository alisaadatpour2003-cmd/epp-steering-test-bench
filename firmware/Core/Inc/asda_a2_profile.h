#ifndef ASDA_A2_PROFILE_H
#define ASDA_A2_PROFILE_H
#include "asda_a2_cycle.h"
bool A2_SineAmplitude(int32_t counts_per_rev,int32_t amplitude_mdeg,int32_t *amplitude_puu);
bool A2_BuildSine(A2_Waypoint *points,uint32_t count,int32_t origin,int32_t amplitude_puu,uint32_t cycles);
#endif
