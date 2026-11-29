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

// fp::VoicePool against a fake two-stage chain: the stage contract, placement, the packing invariant, release,
// retire, steals, culls and cost.

#include "dsp/core/flush_to_zero.h"
#include "synth/pool/stage.h"

#include "pool_fake_chain.h"

#include <array>
#include <cppspec.hpp>
#include <cstdint>
#include <span>

#include "support/spec_main.h"

using namespace deluge::synth::fp;

static_assert(pool_stage<pool_fake::Ramp>);
static_assert(pool_stage<pool_fake::Gate>);
static_assert(!has_finished<pool_fake::Ramp>);
static_assert(has_release<pool_fake::Gate> && has_fade<pool_fake::Gate> && has_finished<pool_fake::Gate>);

// clang-format off
describe voice_pool_spec_body("float voice pool", ${
	deluge::dsp::fp::FlushToZero ftz;
	context("the fake chain", _ {
		it("ramps, gates on velocity and releases to silence", _ {
			using pool_fake::Gate;
			using pool_fake::Ramp;
			const Ramp::Shared ramp_shared{};
			const Gate::Shared gate_shared{.release_samples = 3.f, .fade_samples = 2.f};
			const NoteOn on{.note = 60.f, .velocity = 0.5f};
			const auto rc = Ramp::coefficients(ramp_shared, on);
			auto rs = Ramp::start(ramp_shared, on);
			const auto gc = Gate::coefficients(gate_shared, on);
			auto gs = Gate::start(gate_shared, on);
			std::array<deluge::dsp::f32, 4> io{};
			Ramp::render_block(ramp_shared, rc, Ramp::BlockT<deluge::dsp::f32>{.step = 1.f}, rs, std::span<deluge::dsp::f32>{io});
			Gate::render_block(gate_shared, gc, Gate::BlockT<deluge::dsp::f32>{.gain = 2.f}, gs, std::span<deluge::dsp::f32>{io});
			// value 1..4 plus offset 0.6 (note 60 · 0.01), times velocity 0.5 and gain 2.
			expect(io[0]).to_be_within(1e-6f).of(1.6f);
			expect(io[3]).to_be_within(1e-6f).of(4.6f);
			expect(rs.ticks).to_equal(uint32_t{4});
			expect(Gate::finished(gs)).to_equal(false);
			Gate::release(gate_shared, gs);
			Gate::render_block(gate_shared, gc, Gate::BlockT<deluge::dsp::f32>{.gain = 2.f}, gs, std::span<deluge::dsp::f32>{io});
			expect(io[2]).not_().to_equal(0.f); // the third sample still sounds
			expect(io[3]).to_equal(0.f);        // three samples after the release it is silent
			expect(Gate::finished(gs)).to_equal(true);
		});
	});
});
// clang-format on
DELUGE_SPEC(voice_pool_spec, voice_pool_spec_body)
