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
/// @file
/// @brief The SID synth mode's oscillators (sid::render_pair()), as a voice's unison part renders them.

#include "sid_engine_bench.h"

#include "dsp/fixed/osc/sid/oscillator.h"
#include <array>
#include <cstdint>
#include <span>

namespace sid_bench {
namespace {

namespace sid = deluge::dsp::fixed::sid;

int32_t block[kBlock];
sid::Scratch scratch;

} // namespace

Run render_sid(const SidJob& job, float hz) {
	const auto increment = static_cast<uint32_t>(hz / kSampleRate * 0x1p32f);
	std::array<sid::OscillatorState, 2> states{sid::OscillatorState::starting_at(0),
	                                           sid::OscillatorState::starting_at(0)};
	// Oscillator 1 is the one heard (sync restarts oscillator 1); oscillator 0 is the second, or the master
	const bool modulated = job.sync || job.ring;
	const sid::OscillatorSetup heard{
	    .wave = job.wave,
	    .chip = job.chip,
	    .increment = increment,
	    .pulse_width = 1024,
	    .ring = job.ring,
	    .band_limit = true,
	    .gain_start = 0x1p29f,
	    .gain_end = 0x1p29f,
	    .state = &states[1],
	};
	const sid::OscillatorSetup other{
	    .wave = modulated ? sid::Wave::SAW : sid::Wave::PULSE,
	    .chip = job.chip,
	    .increment = modulated ? static_cast<uint32_t>(increment / 2.3f) : static_cast<uint32_t>(increment * 1.5f),
	    .pulse_width = 2048,
	    .ring = false,
	    .band_limit = true,
	    .gain_start = modulated ? 0.f : 0x1p29f,
	    .gain_end = modulated ? 0.f : 0x1p29f,
	    .state = &states[0],
	};
	const std::array<const sid::OscillatorSetup*, 2> oscillators{(modulated || job.second_heard) ? &other : nullptr,
	                                                             &heard};
	const std::span<int32_t> out{block, kBlock};

	auto* audio = new int16_t[kTimedSamples];
	sid::render_pair(oscillators, job.sync, out, sid::Output::REPLACE, scratch); // note-on block, untimed

	uint32_t instructions = 0;
	for (int b = 0; b < kTimedBlocks; b++) {
		const uint32_t start = counter();
		sid::render_pair(oscillators, job.sync, out, sid::Output::REPLACE, scratch);
		instructions += counter() - start;
		for (int i = 0; i < kBlock; i++) {
			audio[b * kBlock + i] = static_cast<int16_t>(block[i] >> 16);
		}
	}
	return {.instructions = instructions, .audio = audio};
}

} // namespace sid_bench
