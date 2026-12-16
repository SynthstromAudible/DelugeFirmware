// The multi-function timers, as the firmware has them, but with their registers in the host's own memory: the timers
// don't run, so each reads 0, as the scheduler's clock stands still (unbuilt_scheduler.cpp), e.g. for the random seed
// a new song takes (seedRandom()).
#pragma once
#include "RZA1/system/iodefine.h"
#undef MTU2
#ifdef __cplusplus
extern "C" {
#endif
extern struct st_mtu2 host_mtu2;
#ifdef __cplusplus
}
#endif
#define MTU2 host_mtu2 // NOLINT(cppcoreguidelines-macro-usage)
#include_next "RZA1/mtu/mtu.h"
