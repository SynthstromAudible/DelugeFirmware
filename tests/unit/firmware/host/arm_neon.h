// The firmware's NEON intrinsics, which SIMDe provides on a host without them.
#pragma once
#define SIMDE_ENABLE_NATIVE_ALIASES
#include "arm/neon.h"
#include <string.h>

// The instruction takes an address of any alignment, and the oscillators read pairs of 16-bit samples from their tables
// with it. SIMDe reads through the pointer, which UBSan stops at when it isn't aligned to 32 bits, so copy it first.
static inline uint32x4_t hostVld1qLaneU32(void const* address, uint32x4_t vector, int lane) {
	uint32_t value;
	memcpy(&value, address, sizeof(value));
	return simde_vld1q_lane_u32(&value, vector, lane);
}
#undef vld1q_lane_u32
#define vld1q_lane_u32(address, vector, lane) hostVld1qLaneU32((address), (vector), (lane))
