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

// The float mod matrix's LFOs: each shape, free and synced rates, the beat lock, the random shapes' draws, and the
// warbler's smooth curve; a digest pins every bit, the same on the host, the A9 and under the firmware's float flags.

#include "dsp/core/pack_f32.h"
#include "dsp/core/sample.h"
#include "synth/matrix_float/lfo.h"

#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>

#include "support/spec_main.h"
#include <cppspec.hpp>

namespace {

using deluge::dsp::f32;
namespace mf = deluge::synth::matrix_float;
using mf::LfoShape;
using mf::LfoSync;

constexpr f32 kRate = 44100.f;

f32 at(LfoShape shape, f32 phase) {
	const mf::LfoSettings s{.shape = shape};
	mf::LfoState state;
	mf::lfo_start(s, state, 7, {});
	state.phase = phase;
	return mf::lfo_value(s, state);
}

uint32_t digest() {
	uint32_t h = 2166136261U;
	for (int shape = 0; shape < 7; ++shape) {
		const mf::LfoSettings s{.shape = static_cast<LfoShape>(shape)};
		mf::LfoState state;
		mf::lfo_start(s, state, 1234, {});
		for (int b = 0; b < 2000; ++b) {
			h = (h ^ std::bit_cast<uint32_t>(mf::lfo_value(s, state))) * 16777619U;
			mf::lfo_advance(s, state, 3.7f, 128, kRate, {});
		}
	}
	return h;
}

} // namespace

// clang-format off
describe matrix_float_lfo_spec_body("float mod matrix LFOs", ${
	it("gives each lane of a bank of four what it gives alone, every shape, bit for bit", _ {
		const std::array<mf::LfoSettings, 4> first{{{.shape = LfoShape::Sine},
		                                            {.shape = LfoShape::Triangle, .phase = 0.3f},
		                                            {.shape = LfoShape::Warbler},
		                                            {.shape = LfoShape::SampleAndHold, .phase = 0.9f}}};
		const std::array<mf::LfoSettings, 4> second{{{.shape = LfoShape::Square, .phase = 0.1f},
		                                             {.shape = LfoShape::Saw},
		                                             {.shape = LfoShape::RandomWalk},
		                                             {.shape = LfoShape::Sine, .phase = 0.7f}}};
		std::size_t differ = 0;
		for (const auto& set : {first, second}) {
			mf::LfoBank<deluge::dsp::Pack<f32, 4>> bank;
			std::array<mf::LfoState, 4> alone{};
			for (std::size_t k = 0; k < 4; ++k) {
				mf::lfo_start(set[k], bank, 11 + static_cast<uint32_t>(k), {}, k);
				mf::lfo_start(set[k], alone[k], 11 + static_cast<uint32_t>(k), {});
			}
			for (int b = 0; b < 400; ++b) {
				const std::array<f32, 4> v = mf::lfo_values(set, bank);
				for (std::size_t k = 0; k < 4; ++k) {
					const f32 hz = 0.7f + (2.3f * static_cast<f32>(k));
					differ += std::bit_cast<uint32_t>(v[k]) != std::bit_cast<uint32_t>(mf::lfo_value(set[k], alone[k]))
					              ? 1
					              : 0;
					mf::lfo_advance(set[k], bank, hz, 128, kRate, {}, k);
					mf::lfo_advance(set[k], alone[k], hz, 128, kRate, {});
				}
			}
		}
		expect(differ).to_equal(std::size_t{0});
	});

	it("gives each part of a one-LFO bank what it gives alone, every shape, bit for bit", _ {
		std::size_t differ = 0;
		for (const LfoShape shape : {LfoShape::Sine, LfoShape::Triangle, LfoShape::Square, LfoShape::Saw,
		                             LfoShape::SampleAndHold, LfoShape::RandomWalk, LfoShape::Warbler}) {
			const mf::LfoSettings s{.shape = shape, .phase = 0.2f};
			mf::LfoBank<deluge::dsp::Pack<f32, 4>> parts;
			std::array<mf::LfoState, 4> alone{};
			for (std::size_t k = 0; k < 4; ++k) {
				mf::lfo_start(s, parts, 31 + static_cast<uint32_t>(k), {}, k);
				mf::lfo_start(s, alone[k], 31 + static_cast<uint32_t>(k), {});
			}
			for (int b = 0; b < 300; ++b) {
				const auto v = mf::lfo_values(s, parts);
				for (std::size_t k = 0; k < 4; ++k) {
					const f32 hz = 0.9f + (1.7f * static_cast<f32>(k));
					differ += std::bit_cast<uint32_t>(v.get(k)) != std::bit_cast<uint32_t>(mf::lfo_value(s, alone[k])) ? 1 : 0;
					mf::lfo_advance(s, parts, hz, 128, kRate, {}, k);
					mf::lfo_advance(s, alone[k], hz, 128, kRate, {});
				}
			}
		}
		expect(differ).to_equal(std::size_t{0});
	});

	it("draws each periodic shape from its phase", _ {
		expect(at(LfoShape::Sine, 0.f)).to_equal(0.f);
		expect(at(LfoShape::Sine, 0.25f)).to_be_within(1e-6f).of(1.f);
		expect(at(LfoShape::Triangle, 0.f)).to_equal(0.f);
		expect(at(LfoShape::Triangle, 0.25f)).to_equal(1.f);
		expect(at(LfoShape::Triangle, 0.5f)).to_equal(0.f);
		expect(at(LfoShape::Triangle, 0.75f)).to_equal(-1.f);
		expect(at(LfoShape::Square, 0.25f)).to_equal(1.f);
		expect(at(LfoShape::Square, 0.75f)).to_equal(-1.f);
		expect(at(LfoShape::Saw, 0.f)).to_equal(-1.f);
		expect(at(LfoShape::Saw, 0.5f)).to_equal(0.f);
	});
	it("runs a free LFO at its rate", _ {
		const mf::LfoSettings s{};
		mf::LfoState state;
		mf::lfo_start(s, state, 1, {});
		for (int b = 0; b < 172; ++b) {
			mf::lfo_advance(s, state, 2.f, 128, kRate, {});
		}
		mf::lfo_advance(s, state, 2.f, 22050 - (172 * 128), kRate, {}); // half a second: a whole cycle at 2 Hz
		expect(std::fmin(state.phase, 1.f - state.phase)).to_be_less_than(1e-4f);
	});
	it("takes a synced rate from the tempo, straight, triplet or dotted", _ {
		const mf::Clock clock{.tempo = 120.f, .valid = true};
		expect(mf::lfo_hz({.sync = LfoSync::D4}, 0.1f, clock)).to_equal(2.f);
		expect(mf::lfo_hz({.sync = LfoSync::D4, .feel = mf::LfoFeel::Triplet}, 0.1f, clock)).to_be_within(1e-6f).of(3.f);
		expect(mf::lfo_hz({.sync = LfoSync::D4, .feel = mf::LfoFeel::Dotted}, 0.1f, clock)).to_be_within(1e-6f).of(4.f / 3.f);
		expect(mf::lfo_hz({.sync = LfoSync::D1}, 0.1f, clock)).to_equal(0.5f);
		expect(mf::lfo_hz({.sync = LfoSync::D4}, 0.1f, {})).to_equal(2.f); // no clock: 120 BPM
		expect(mf::lfo_hz({}, 0.3f, clock)).to_equal(0.3f);
	});
	it("locks a synced free-running LFO to the beat while the song plays", _ {
		const mf::LfoSettings s{.sync = LfoSync::D4, .phase = 0.25f};
		mf::LfoState state;
		mf::lfo_start(s, state, 1, {.tempo = 120.f, .beat = 1.5, .playing = true, .valid = true, .beat_valid = true});
		expect(state.phase).to_equal(0.75f);
		mf::lfo_advance(s, state, 2.f, 128, kRate, {.tempo = 120.f, .beat = 3.0, .playing = true, .valid = true, .beat_valid = true});
		expect(state.phase).to_equal(0.25f);
		// Stopped: it runs on from where it was
		mf::lfo_advance(s, state, 2.f, 11025, kRate, {.tempo = 120.f, .beat = 3.0, .playing = false, .valid = true});
		expect(state.phase).to_be_within(1e-6f).of(0.75f);
		// A note-triggered LFO never locks
		expect(mf::locks_to_beat({.trigger = mf::LfoTrigger::Note, .sync = LfoSync::D4},
		                         {.playing = true, .valid = true})).to_equal(false);
	});
	it("holds a sample through its cycle and takes a new one at the next", _ {
		const mf::LfoSettings s{.shape = LfoShape::SampleAndHold};
		mf::LfoState state;
		mf::lfo_start(s, state, 99, {});
		const f32 first = mf::lfo_value(s, state);
		for (int b = 0; b < 10; ++b) {
			mf::lfo_advance(s, state, 1.f, 128, kRate, {}); // 0.03 of a cycle each
		}
		expect(mf::lfo_value(s, state)).to_equal(first);
		mf::lfo_advance(s, state, 1.f, 44100, kRate, {});
		expect(mf::lfo_value(s, state)).not_().to_equal(first);
		expect(mf::lfo_value(s, state)).to_be_greater_than(-1.0001f);
		expect(mf::lfo_value(s, state)).to_be_less_than(1.f);
	});
	it("draws a new sample at each cycle's start, whatever the start phase", _ {
		const mf::LfoSettings s{.shape = LfoShape::SampleAndHold};
		for (const f32 start : {0.f, 0.6f}) {
			mf::LfoState state;
			mf::lfo_start(mf::LfoSettings{.shape = LfoShape::SampleAndHold, .phase = start}, state, 3, {});
			const f32 first = mf::lfo_value(s, state);
			const f32 to_end = (1.f - start) - 0.01f;
			mf::lfo_advance(s, state, 1.f, static_cast<uint32_t>(to_end * kRate), kRate, {}); // just short of the cycle
			expect(mf::lfo_value(s, state)).to_equal(first);
			mf::lfo_advance(s, state, 1.f, static_cast<uint32_t>(0.02f * kRate), kRate, {}); // just past it
			expect(mf::lfo_value(s, state)).not_().to_equal(first);
		}
	});
	it("locks to a beat before the song's start, and takes a tempo without a beat", _ {
		const mf::LfoSettings s{.sync = LfoSync::D4, .shape = LfoShape::Saw};
		mf::LfoState state;
		mf::lfo_start(s, state, 1, {.tempo = 120.f, .beat = -0.25, .playing = true, .valid = true, .beat_valid = true});
		expect(state.phase).to_equal(0.75f);
		expect(mf::lfo_value(s, state)).to_equal(0.5f);
		expect(mf::lfo_hz(s, 0.1f, {.tempo = 90.f, .valid = true})).to_equal(1.5f);
		expect(mf::locks_to_beat(s, {.tempo = 90.f, .playing = true, .valid = true})).to_equal(false);
		expect(mf::lfo_hz(s, 0.1f, {.tempo = 1e9f, .valid = true})).to_be_less_than(17.f); // a wild tempo clamped
	});
	it("eases the warbler into each target, the same at any block length", _ {
		const mf::LfoSettings s{.shape = LfoShape::Warbler};
		mf::LfoState state;
		mf::lfo_start(s, state, 5, {});
		mf::lfo_advance(s, state, 1.f, 22050 - 4, kRate, {}); // just short of a half cycle
		const f32 before = mf::lfo_value(s, state);
		const f32 target = state.to;
		mf::lfo_advance(s, state, 1.f, 8, kRate, {}); // just past it
		expect(state.from).to_equal(target);
		expect(std::fabs(before - target)).to_be_less_than(1e-6f);
		expect(std::fabs(mf::lfo_value(s, state) - target)).to_be_less_than(1e-6f);
		mf::LfoState short_blocks;
		mf::LfoState long_blocks;
		mf::lfo_start(s, short_blocks, 5, {});
		mf::lfo_start(s, long_blocks, 5, {});
		f32 worst = 0.f;
		for (int b = 0; b < 400; ++b) {
			for (int k = 0; k < 4; ++k) {
				mf::lfo_advance(s, short_blocks, 3.f, 32, kRate, {});
			}
			mf::lfo_advance(s, long_blocks, 3.f, 128, kRate, {});
			worst = std::fmax(worst, std::fabs(mf::lfo_value(s, short_blocks) - mf::lfo_value(s, long_blocks)));
		}
		expect(worst).to_be_less_than(1e-4f);
	});
	it("computes the same bits everywhere", _ {
		expect(digest()).to_equal(2916858807U);
	});
});
// clang-format on
DELUGE_SPEC(matrix_float_lfo_spec, matrix_float_lfo_spec_body)
