#pragma once

/// @file
/// @brief The device's hold time, in the milliseconds the shell's input lowering times a hold in.

#include "definitions_cxx.hpp" // kSampleRate
#include "storage/flash_storage.h"

import std.compat;

namespace deluge::app {

/// @brief The device's hold time in milliseconds, as the settings menu has it now (`FlashStorage::holdTime`, in audio
///        samples): the lowering takes it up on each pass, so a change in the menu holds from the next press.
/// @return Milliseconds, truncated.
[[nodiscard]] inline uint16_t hold_time_ms() {
	// Through the FPU (the A9 has no divide): a double quotient of these integers truncates as the integer one would.
	return static_cast<uint16_t>(static_cast<double>(FlashStorage::holdTime) * 1000.0
	                             / static_cast<double>(kSampleRate));
}

} // namespace deluge::app
