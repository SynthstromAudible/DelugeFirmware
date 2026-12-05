// The host has no interrupts: masking them and critical sections do nothing.
#pragma once
#include <cstdint>

#define RENDER_INTERRUPT_MASK 3

static inline void DISABLE_ALL_INTERRUPTS() {
}
static inline void ENABLE_INTERRUPTS() {
}
struct InterruptsDisabled {};
struct CriticalSectionGuard : InterruptsDisabled {};
struct ISRCriticalSectionGuard : InterruptsDisabled {};
struct InterruptMaskGuard {
	explicit InterruptMaskGuard(uint8_t /*level*/) {}
};
