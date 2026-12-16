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
#include "util/synth_noise.h"
#include "dsp/fixed/noise/cong.h"

#include <atomic>
#include <cstdint>

namespace deluge {
/// The boot seed; seedRandom() (when a song starts) and the host harness reseed it.
dsp::fixed::Cong synth_noise{380116160};

namespace {
/// The pattern generator's state: a congruential step, as synth_noise's.
std::atomic<uint32_t> g_patternNoise{380116160};
} // namespace

uint8_t next_pattern_byte() {
	uint32_t state = g_patternNoise.load(std::memory_order_relaxed);
	uint32_t next = 0;
	do {
		next = (state * 69069U) + 1234567U;
	} while (!g_patternNoise.compare_exchange_weak(state, next, std::memory_order_relaxed));
	return static_cast<uint8_t>(next >> 24);
}

void seed_pattern_noise(uint32_t seed) {
	g_patternNoise.store(seed, std::memory_order_relaxed);
}
} // namespace deluge

extern "C" void deluge_seed_noise(uint32_t seed) {
	deluge::synth_noise.seed(seed);
	deluge::seed_pattern_noise(seed);
}
