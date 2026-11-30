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

/// The oscillators into @p out, in one pass: out (+)= Σ wave · gain, as Q31 (the conversion saturates). @p a and
/// @p b are the oscillators' blocks, each null if it's silent (then its gain isn't read). The last vector is done
/// whole: @p out has room (render_part()), and so do the blocks (Scratch::Work)
template <bool kAdd, bool kA, bool kB>
void mix(int32_t* out, int32_t n, const float* a, OutputGain gain_a, const float* b, OutputGain gain_b) {
	Argon<float> ga = gain_a.lanes();
	Argon<float> gb = gain_b.lanes();
	const Argon<float> step_a{gain_a.per_sample * 4.f};
	const Argon<float> step_b{gain_b.per_sample * 4.f};
	for (int32_t i = 0; i < n; i += 4) {
		Argon<float> sum{0.f};
		if constexpr (kA) {
			sum = Argon<float>::Load(a + i) * ga;
			ga = ga + step_a;
		}
		if constexpr (kB) {
			sum = sum.MultiplyAdd(Argon<float>::Load(b + i), gb);
			gb = gb + step_b;
		}
		Argon<int32_t> q = sum.ConvertTo<int32_t>();
		if constexpr (kAdd) {
			q = q + Argon<int32_t>::Load(out + i);
		}
		q.StoreTo(out + i);
	}
}

/// mix(), with its template arguments picked at run time
void mix_into(Buffer out, Output output, const float* a, OutputGain gain_a, const float* b, OutputGain gain_b) {
	int32_t* raw = raw_view(out).data();
	const auto n = static_cast<int32_t>(out.size());
	const bool add = output == Output::ADD;
	const int which = (a != nullptr ? 1 : 0) | (b != nullptr ? 2 : 0);
	switch (which) {
	case 0:
		if (!add) {
			std::fill_n(raw, n, 0);
		}
		return;
	case 1:
		add ? mix<true, true, false>(raw, n, a, gain_a, b, gain_b)
		    : mix<false, true, false>(raw, n, a, gain_a, b, gain_b);
		return;
	case 2:
		add ? mix<true, false, true>(raw, n, a, gain_a, b, gain_b)
		    : mix<false, false, true>(raw, n, a, gain_a, b, gain_b);
		return;
	default:
		add ? mix<true, true, true>(raw, n, a, gain_a, b, gain_b)
		    : mix<false, true, true>(raw, n, a, gain_a, b, gain_b);
		return;
	}
}

/// Warper @p setup's increment, for a target at @p target_increment. 0 for a warper that's off
[[gnu::always_inline]] inline uint32_t warper_increment(const WarperSetup& setup, TargetPitch target) {
	uint32_t increment = 0;
	if (setup.type == WarpType::OFF) {
		return increment;
	}
	with_row<WarpRows>(setup.type, [&]<class W>() { increment = W::increment(target, setup.params); });
	return increment;
}

} // namespace part_internal

namespace part_internal {

/// Whether @p setup is to be rendered at all this block
[[gnu::always_inline]] inline bool sounding(const OscillatorSetup* setup) {
	return setup != nullptr && setup->state != nullptr && (setup->gain.start != 0.f || setup->gain.end != 0.f);
}

/// What a unit gets when no warper is on
constexpr Effects kNoEffects{};

/// Whether @p setup, given what the warpers left it, can go straight into the output (render_unit_into), band limited
/// or not
[[gnu::always_inline]] inline bool plain(const OscillatorSetup& setup, const Effects& own) {
	return setup.feedback.start == 0.f && setup.feedback.end == 0.f && own.phase_offset.empty() && own.resets.empty();
}

/// The warpers, rendered: what they leave each oscillator. Out of line, so render_part's usual path (no warpers)
/// carries none of this
[[gnu::noinline]] std::array<Effects, 2> render_warpers(const std::array<const OscillatorSetup*, 2>& oscillators,
                                                        const std::array<WarperSetup, 2>& warpers, bool band_limit,
                                                        size_t n, float per_n, Scratch& scratch) {
	// What the warpers leave for each target, by Target
	std::array<EffectsBuilder, 3> effects{
	    EffectsBuilder{scratch.offsets[0], scratch.resets[0], n},
	    EffectsBuilder{scratch.offsets[1], scratch.resets[1], n},
	    EffectsBuilder{scratch.offsets[2], scratch.resets[2], n},
	};

	// A warper's pitch comes from its target's, so warper 1's comes first: warper 2's target may be warper 1
	auto oscillator_pitch = [&](Target target) {
		const OscillatorSetup* setup = oscillators[target == Target::OSC2 ? 1 : 0];
		return setup != nullptr ? TargetPitch{setup->increment, setup->base_increment} : TargetPitch{0u, 0u};
	};
	const WarperSetup& warper1 = warpers[0];
	const WarperSetup& warper2 = warpers[1];
	const bool warper1_valid = warper1.target != Target::WARP1; // warper 1 can't warp itself
	const uint32_t warper1_increment = warper_increment(warper1, oscillator_pitch(warper1.target));
	const uint32_t warper2_increment =
	    warper_increment(warper2, warper2.target == Target::WARP1 ? TargetPitch{warper1_increment, warper1_increment}
	                                                              : oscillator_pitch(warper2.target));
	const std::array<uint32_t, 2> increments{warper1_increment, warper2_increment};

	// Render a warper's base shape (warped by what's been left for it) and hand its effect to its target
	auto render_warper = [&](size_t w, const Effects& warps) {
		const WarperSetup& setup = warpers[w];
		if (setup.type == WarpType::OFF || setup.state == nullptr) {
			return;
		}
		with_row<WarpRows>(setup.type, [&]<class W>() {
			UnitOutput rendered{};
			rendered.samples = render_unit<typename W::Core>(
			    scratch.warpers[w], static_cast<int32_t>(n), increments[w], setup.params, W::feedback(setup.params),
			    setup.feedback_path, warps, band_limit, *setup.state, scratch.phases, per_n, &rendered.track);
			W::publish(rendered, setup.params, effects[static_cast<size_t>(setup.target)]);
		});
	};
	render_warper(1, Effects{});
	if (warper1_valid) {
		render_warper(0, effects[static_cast<size_t>(Target::WARP1)].effects());
	}
	return {effects[static_cast<size_t>(Target::OSC1)].effects(), effects[static_cast<size_t>(Target::OSC2)].effects()};
}

/// The oscillators that aren't plain (warped or fed back), rendered to float and mixed into @p out.
/// Oscillator 2 first, as the warpers' order. Out of line, as render_warpers()
/// @param own What the warpers left each oscillator, or null if no warper's on
[[gnu::noinline]] void render_and_mix(const std::array<const OscillatorSetup*, 2>& oscillators,
                                      const std::array<Effects, 2>* own, Buffer out, Output output, float per_n,
                                      Scratch& scratch) {
	const auto n = static_cast<int32_t>(out.size());
	std::array<const float*, 2> rendered{nullptr, nullptr};
	std::array<OutputGain, 2> gains{};
	for (const size_t o : {size_t{1}, size_t{0}}) {
		const OscillatorSetup* setup = oscillators[o];
		const Effects& effects = own != nullptr ? (*own)[o] : kNoEffects;
		if (!sounding(setup) || plain(*setup, effects)) {
			continue;
		}
		with_row<CoreRows>(setup->model, [&]<class C>() {
			rendered[o] =
			    render_unit<C>(scratch.oscillators[o], n, setup->increment, setup->params, setup->feedback,
			                   FeedbackPath::LAGGED, effects, setup->band_limit, *setup->state, scratch.phases, per_n)
			        .data();
		});
		gains[o] = OutputGain::from(setup->gain, per_n);
	}
	mix_into(out, output, rendered[0], gains[0], rendered[1], gains[1]);
}

/// The oscillators into @p out, given what the warpers left them (@p own, or null if no warper's on)
[[gnu::always_inline]] inline void render_oscillators(const std::array<const OscillatorSetup*, 2>& oscillators,
                                                      const std::array<Effects, 2>* own, Buffer out, Output output,
                                                      float per_n, Scratch& scratch) {
	const size_t n = out.size();
	auto effects = [&](size_t o) -> const Effects& { return own != nullptr ? (*own)[o] : kNoEffects; };

	// A plain oscillator goes straight into the output as it renders. Any other is rendered to float and mixed first,
	// as the first write decides whether the output is overwritten; then each plain one adds
	const std::array<bool, 2> is_plain{sounding(oscillators[0]) && plain(*oscillators[0], effects(0)),
	                                   sounding(oscillators[1]) && plain(*oscillators[1], effects(1))};
	const bool others = (sounding(oscillators[0]) && !is_plain[0]) || (sounding(oscillators[1]) && !is_plain[1]);
	bool add = output == Output::ADD;
	if (others || (!add && !is_plain[0] && !is_plain[1])) {
		render_and_mix(oscillators, own, out, add ? Output::ADD : Output::REPLACE, per_n, scratch);
		add = true;
	}
	int32_t* raw = raw_view(out).data();
	for (const size_t o : {size_t{0}, size_t{1}}) {
		if (!is_plain[o]) {
			continue;
		}
		const OscillatorSetup& setup = *oscillators[o];
		const OutputGain level = OutputGain::from(setup.gain, per_n);
		with_row<CoreRows>(setup.model, [&]<class C>() {
			if (add) {
				render_unit_into<C, true>(raw, static_cast<int32_t>(n), setup.increment, setup.params, per_n, level,
				                          setup.band_limit, *setup.state);
			}
			else {
				render_unit_into<C, false>(raw, static_cast<int32_t>(n), setup.increment, setup.params, per_n, level,
				                           setup.band_limit, *setup.state);
			}
		});
		add = true;
	}
}

/// render_part() with a warper on: the warpers, then the oscillators with what they left. Out of line, so the usual
/// path (no warpers) makes none of the effects at all
[[gnu::noinline]] void render_part_warped(const std::array<const OscillatorSetup*, 2>& oscillators,
                                          const std::array<WarperSetup, 2>& warpers, bool band_limit, Buffer out,
                                          Output output, float per_n, Scratch& scratch) {
	const std::array<Effects, 2> own = render_warpers(oscillators, warpers, band_limit, out.size(), per_n, scratch);
	render_oscillators(oscillators, &own, out, output, per_n, scratch);
}

} // namespace part_internal

void render_part(const std::array<const OscillatorSetup*, 2>& oscillators, const std::array<WarperSetup, 2>& warpers,
                 bool band_limit, Buffer out, Output output, Scratch& scratch) {
	using namespace part_internal;
	const float per_n = 1.f / static_cast<float>(out.size());
	if (warpers[0].type != WarpType::OFF || warpers[1].type != WarpType::OFF) [[unlikely]] {
		render_part_warped(oscillators, warpers, band_limit, out, output, per_n, scratch);
		return;
	}
	render_oscillators(oscillators, nullptr, out, output, per_n, scratch);
}

} // namespace deluge::dsp::fixed::analog
