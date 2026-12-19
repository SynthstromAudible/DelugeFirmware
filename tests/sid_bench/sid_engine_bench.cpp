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

#include "dsp/filter/sid_filter.h"
#include "dsp/fixed/osc/sid/oscillator.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <span>

namespace sid_bench {
namespace {

namespace sid = deluge::dsp::fixed::sid;

alignas(16) int32_t block[kBlock + 4]; // room for the last vector, as render_pair() may write it whole
sid::Scratch scratch;

} // namespace

namespace {

/// The frequency param's value at FC @p fc: the knob for it is fc / 2047 of 50, and the param there
/// 4,000,000 · 2^((knob − 25) / 50 · 11.2)
q31_t frequency_at(float fc) {
	const float knob = fc / 2047.f * 50.f;
	return static_cast<q31_t>(4000000.f * std::exp2((knob - 25.f) / 50.f * 11.2f));
}

FilterMode mode_of(SidFilterMode filter) {
	return filter == SidFilterMode::MOS8580 ? FilterMode::SID_8580 : FilterMode::SID_6581;
}

} // namespace

Run render_sid(const SidJob& job, float hz, SidFilterMode filter, bool configure_each_block, int block_length) {
	const auto increment = static_cast<uint32_t>(hz / kSampleRate * 0x1p32f);
	// Through the filter, the level a full-level oscillator reaches it at in a voice (its peak about 0.0162 of full
	// scale), which is what the 6581's distortion goes by; without, full scale as before
	const bool filtered = filter != SidFilterMode::NONE;
	constexpr auto kResonance = static_cast<q31_t>(8.f / 15.f * 0x1p29f);
	const float gain = filtered ? 0.0162f * 0x1p31f : 0x1p29f;
	deluge::dsp::filter::SidFilter sidFilter;
	if (filtered) {
		sidFilter.reset(false);
		sidFilter.dryFade = 0.f;
		// FC 512 and res 8, as the reSID renders
		sidFilter.configure(frequency_at(512.f), kResonance, mode_of(filter), 0, 0);
	}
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
	    .gain_start = gain,
	    .gain_end = gain,
	    .state = &states[1],
	};
	const sid::OscillatorSetup other{
	    .wave = modulated ? sid::Wave::SAW : sid::Wave::PULSE,
	    .chip = job.chip,
	    .increment = modulated ? static_cast<uint32_t>(increment / 2.3f) : static_cast<uint32_t>(increment * 1.5f),
	    .pulse_width = 2048,
	    .ring = false,
	    .band_limit = true,
	    .gain_start = modulated ? 0.f : gain,
	    .gain_end = modulated ? 0.f : gain,
	    .state = &states[0],
	};
	const std::array<const sid::OscillatorSetup*, 2> oscillators{(modulated || job.second_heard) ? &other : nullptr,
	                                                             &heard};
	const std::span<int32_t> out{block, kBlock};

	auto* audio = new int16_t[kTimedSamples];
	sid::render_pair(oscillators, job.sync, out, sid::Output::REPLACE, scratch); // note-on block, untimed

	uint32_t instructions = 0;
	int calls = 0;
	for (int b = 0; b < kTimedBlocks; b++) {
		const uint32_t start = counter();
		if (block_length == kBlock) {
			// One call, as the 128-sample rows have always been timed
			sid::render_pair(oscillators, job.sync, out, sid::Output::REPLACE, scratch);
			if (filtered) {
				if (configure_each_block) {
					// FC 400 to 1196 and back down, a step a call
					sidFilter.configure(frequency_at(400.f + (static_cast<float>(calls % 200) * 4.f)), kResonance,
					                    mode_of(filter), 0, 0);
				}
				sidFilter.filterMono(block, block + kBlock);
			}
			calls++;
		}
		// Otherwise each kBlock in calls of block_length (the last of them shorter), as the Deluge renders whatever's
		// due
		for (int done = 0; block_length != kBlock && done < kBlock; done += block_length) {
			const int n = std::min(block_length, kBlock - done);
			sid::render_pair(oscillators, job.sync, out.subspan(done, n), sid::Output::REPLACE, scratch);
			if (filtered) {
				if (configure_each_block) {
					// FC 400 to 1196 and back down, a step a call
					sidFilter.configure(frequency_at(400.f + (static_cast<float>(calls % 200) * 4.f)), kResonance,
					                    mode_of(filter), 0, 0);
				}
				sidFilter.filterMono(block + done, block + done + n);
			}
			calls++;
		}
		instructions += counter() - start;
		// Filtered, the level's 16 times lower: brought back up for the .wav
		const int shift = filtered ? 12 : 16;
		for (int i = 0; i < kBlock; i++) {
			audio[b * kBlock + i] = static_cast<int16_t>(std::clamp<int32_t>(block[i] >> shift, -32768, 32767));
		}
	}
	return {.instructions = instructions, .audio = audio};
}

uint32_t sid_filter_configure_instructions(SidFilterMode filter) {
	deluge::dsp::filter::SidFilter sidFilter;
	sidFilter.reset(false);
	constexpr int kCalls = 1024;
	uint32_t instructions = 0;
	for (int i = 0; i < kCalls; i++) {
		// FC, resonance and morph each across their ranges
		const q31_t frequency = frequency_at(static_cast<float>(i * 2));
		const uint32_t start = counter();
		sidFilter.configure(frequency, i << 19, mode_of(filter), i << 21, 0);
		instructions += counter() - start;
	}
	return instructions / kCalls;
}

} // namespace sid_bench
