/*
 * Copyright © 2026 Synthstrom Audible Limited
 *
 * This file is part of The Synthstrom Audible Deluge Firmware.
 *
 * The Synthstrom Audible Deluge Firmware is free software: you can redistribute it and/or modify it under the
 * terms of the GNU General Public License as published by the Free Software Foundation,
 * either version 3 of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY;
 * without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along with this program.
 * If not, see <https://www.gnu.org/licenses/>.
 */

#pragma once

#include <cstdint>

/// Host test instrumentation: an order-sensitive digest of every MIDI message and CV voltage the firmware sends, so a
/// harness can check the outputs byte for byte against a record. Device builds compile none of it.
namespace deluge::output_trace {

#ifdef DELUGE_HOST
struct Digest {
	uint32_t count = 0;
	uint64_t hash = 0xcbf29ce484222325ull; ///< FNV-1a over the words, in order

	void add(uint32_t word) {
		count++;
		for (int32_t b = 0; b < 4; b++) {
			hash ^= (word >> (8 * b)) & 0xffu;
			hash *= 0x100000001b3ull;
		}
	}
	void reset() { *this = {}; }
};

inline Digest midi;
inline Digest cv;

inline void noteMidi(uint8_t status_type, uint8_t channel, uint8_t data1, uint8_t data2) {
	midi.add(static_cast<uint32_t>(status_type) | (static_cast<uint32_t>(channel) << 8)
	         | (static_cast<uint32_t>(data1) << 16) | (static_cast<uint32_t>(data2) << 24));
}
inline void noteCv(uint8_t channel, uint16_t voltage) {
	cv.add(static_cast<uint32_t>(channel) | (static_cast<uint32_t>(voltage) << 8));
}
#else
inline void noteMidi(uint8_t, uint8_t, uint8_t, uint8_t) {
}
inline void noteCv(uint8_t, uint16_t) {
}
#endif

} // namespace deluge::output_trace
