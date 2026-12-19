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
/// @brief The reference: the complex synth mode's oscillators (analog::render_part()), as a voice's unison part
/// renders them, band limited.

#include "va_bench.h"

#include <algorithm>

#include "dsp/fixed/osc/analog/part.h"
#include <array>
#include <cstdint>

namespace sid_bench {
namespace {

namespace analog = deluge::dsp::fixed::analog;

analog::BlockParams::Ramp held(float value) {
	return {.start = value, .end = value};
}

alignas(16) int32_t block[kBlock + 4];
analog::Scratch scratch;

} // namespace

Run render_va(const VaJob& job, float hz, int block_length) {
	const auto increment = static_cast<uint32_t>(hz / kSampleRate * 0x1p32f);
	analog::UnitState states[4] = {analog::UnitState::starting_at(0), analog::UnitState::starting_at(0),
	                               analog::UnitState::starting_at(0), analog::UnitState::starting_at(0)};
	const analog::BlockParams plain{.timbre = held(0.f), .colour = held(0.f), .shape = held(0.f)};
	const analog::OscillatorSetup first{
	    .model = analog::Model::SAW,
	    .increment = increment,
	    .params = plain,
	    .gain = held(0x1p29f),
	    .band_limit = true,
	    .state = &states[0],
	};
	const analog::OscillatorSetup second{
	    .model = analog::Model::SQUARE,
	    .increment = static_cast<uint32_t>(increment * 1.5f),
	    .params = plain,
	    .gain = held(0x1p29f),
	    .band_limit = true,
	    .state = &states[1],
	};
	std::array<analog::WarperSetup, 2> warpers{};
	if (job.sync) {
		// A warper's timbre is its pitch as a ratio of its target's (warps/sync.h)
		warpers[0] = {.type = analog::WarpType::SYNC,
		              .params = {.timbre = held(2.3f), .colour = held(0.f), .shape = held(0.f)},
		              .state = &states[2]};
	}
	const std::array<const analog::OscillatorSetup*, 2> oscillators{&first, job.two_oscillators ? &second : nullptr};
	const deluge::dsp::fixed::Buffer out{reinterpret_cast<deluge::dsp::fixed::Buffer::element_type*>(block), kBlock};

	auto* audio = new int16_t[kTimedSamples];
	analog::render_part(oscillators, warpers, out, analog::Output::REPLACE, scratch); // note-on block, untimed

	uint32_t instructions = 0;
	for (int b = 0; b < kTimedBlocks; b++) {
		const uint32_t start = counter();
		if (block_length == kBlock) {
			analog::render_part(oscillators, warpers, out, analog::Output::REPLACE, scratch);
		}
		else {
			for (int done = 0; done < kBlock; done += block_length) {
				const int n = std::min(block_length, kBlock - done);
				analog::render_part(oscillators, warpers, out.subspan(done, n), analog::Output::REPLACE, scratch);
			}
		}
		instructions += counter() - start;
		for (int i = 0; i < kBlock; i++) {
			audio[b * kBlock + i] = static_cast<int16_t>(block[i] >> 16);
		}
	}
	return {.instructions = instructions, .audio = audio};
}

} // namespace sid_bench
