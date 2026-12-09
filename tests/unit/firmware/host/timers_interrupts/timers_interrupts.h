// The host has no interrupts: masking them and critical sections do nothing. The names are the firmware's, and C
// can include this as it can the firmware's.
#pragma once

// NOLINTBEGIN(cppcoreguidelines-macro-usage,cppcoreguidelines-macro-to-enum,modernize-macro-to-enum)
#define RENDER_INTERRUPT_MASK 3
// NOLINTEND(cppcoreguidelines-macro-usage,cppcoreguidelines-macro-to-enum,modernize-macro-to-enum)

// NOLINTBEGIN(readability-identifier-naming)
static inline void DISABLE_ALL_INTERRUPTS() {
}
static inline void ENABLE_INTERRUPTS() {
}
// NOLINTEND(readability-identifier-naming)

#ifdef __cplusplus
#include <cstdint>

struct InterruptsDisabled {};
struct CriticalSectionGuard : InterruptsDisabled {};
struct ISRCriticalSectionGuard : InterruptsDisabled {};
struct InterruptMaskGuard {
	explicit InterruptMaskGuard(uint8_t /*level*/) {}
};
#endif
