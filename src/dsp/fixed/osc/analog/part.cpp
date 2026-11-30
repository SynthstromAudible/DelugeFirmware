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
#include "dsp/fixed/osc/analog/part.h"

#include "dsp/core/buffer_view.h"
#include <algorithm>
#include <argon.hpp>
#include <span>

namespace deluge::dsp::fixed::analog {
// Named rather than anonymous: the DSP library is a unity build
namespace part_internal {

/// A unit's float block (full scale ±1) into Q31 at the standard level (±2^30), exactly @p out's length
void to_standard_level(const float* in, Buffer out) {
	int32_t* raw = raw_view(out).data();
	const auto n = static_cast<int32_t>(out.size());
	int32_t i = 0;
	for (; i + 4 <= n; i += 4) {
		Argon<float>::Load(in + i).ConvertTo<int32_t, 30>().StoreTo(raw + i);
	}
	for (; i < n; i++) {
		raw[i] = static_cast<int32_t>(std::clamp(in[i], -1.999f, 1.999f) * 0x1p30f);
	}
}

/// Warper @p setup's increment, for a target at @p target_increment. 0 for a warper that's off
uint32_t warper_increment(const WarperSetup& setup, uint32_t target_increment) {
	uint32_t increment = 0;
	with_row<WarpRows>(setup.type, [&]<class W>() { increment = W::increment(target_increment, setup.params); });
	return increment;
}

} // namespace part_internal

void render_part(const std::array<OscillatorSetup, 2>& oscillators, const std::array<WarperSetup, 2>& warpers,
                 bool band_limit, const std::array<Buffer, 2>& out, Scratch& scratch) {
	using namespace part_internal;
	const size_t n = out[0].size();

	// What the warpers leave for each target, by Target
	std::array<EffectsBuilder, 3> effects{
	    EffectsBuilder{scratch.offsets[0], n},
	    EffectsBuilder{scratch.offsets[1], n},
	    EffectsBuilder{scratch.offsets[2], n},
	};

	// A warper's pitch is a ratio of its target's, so warper 1's comes first: warper 2's target may be warper 1
	auto oscillator_increment = [&](Target target) { return oscillators[target == Target::OSC2 ? 1 : 0].increment; };
	const WarperSetup& warper1 = warpers[0];
	const WarperSetup& warper2 = warpers[1];
	const bool warper1_valid = warper1.target != Target::WARP1; // warper 1 can't warp itself
	const uint32_t warper1_increment = warper_increment(warper1, oscillator_increment(warper1.target));
	const uint32_t warper2_increment = warper_increment(
	    warper2, warper2.target == Target::WARP1 ? warper1_increment : oscillator_increment(warper2.target));
	const std::array<uint32_t, 2> increments{warper1_increment, warper2_increment};

	// Render a warper's base shape (warped by what's been left for it) and hand its effect to its target
	auto render_warper = [&](size_t w, const Effects& own) {
		const WarperSetup& setup = warpers[w];
		if (setup.type == WarpType::OFF || setup.state == nullptr) {
			return;
		}
		with_row<WarpRows>(setup.type, [&]<class W>() {
			const std::span<const float> rendered = render_unit<typename W::Core>(
			    scratch.warpers[w], static_cast<int32_t>(n), increments[w], setup.params, W::feedback(setup.params),
			    setup.feedback_path, own, band_limit, *setup.state, scratch.phases);
			W::publish(rendered, setup.params, effects[static_cast<size_t>(setup.target)]);
		});
	};
	render_warper(1, Effects{});
	if (warper1_valid) {
		render_warper(0, effects[static_cast<size_t>(Target::WARP1)].effects());
	}

	// Then the oscillators, oscillator 2 first
	for (const size_t o : {size_t{1}, size_t{0}}) {
		const OscillatorSetup& setup = oscillators[o];
		const Target self = o == 0 ? Target::OSC1 : Target::OSC2;
		std::span<const float> rendered;
		if (setup.state != nullptr) {
			const Effects own = effects[static_cast<size_t>(self)].effects();
			with_row<CoreRows>(setup.model, [&]<class C>() {
				rendered =
				    render_unit<C>(scratch.oscillator, static_cast<int32_t>(n), setup.increment, setup.params,
				                   setup.feedback, FeedbackPath::EXACT, own, band_limit, *setup.state, scratch.phases);
			});
		}
		if (rendered.empty()) { // no state, or a model with no row
			std::fill_n(scratch.oscillator.begin(), n, 0.f);
			rendered = std::span<const float>{scratch.oscillator.data(), n};
		}
		to_standard_level(rendered.data(), out[o]);
	}
}

} // namespace deluge::dsp::fixed::analog
