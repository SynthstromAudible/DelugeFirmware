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

/// A warp whose effect can be made a vector at a time as its base shape renders (FM): `modulation(params, per_n)`
/// gives what turns each vector of its samples into its target's phase offsets, and `feeds_back(params)` says cheaply
/// whether its feedback is on (it can't stream then)
template <class W>
concept Streamable = requires(const BlockParams& params, float per_n) {
	W::modulation(params, per_n);
	{ W::feeds_back(params) } -> std::same_as<bool>;
};

/// A warp that can render inside its target's own pass (fused()): `fuse(fusing)` gives the phase source its target's
/// read through (stream_unit()), which also moves the warper on (`finish(n, state)`). `fusable(increment)` says
/// whether it can at its pitch this block, `feeds_back(params)` whether its feedback's on (it can't then, unless it's
/// FusesFedBack), and
/// `kFusesBandLimited` whether its target is band limited fused (else it's only fused when that's not needed)
template <class W>
concept Fusable = requires(const Fusing& fusing, const BlockParams& params, uint32_t increment) {
	W::fuse(fusing);
	{ W::fusable(increment) } -> std::same_as<bool>;
	{ W::feeds_back(params) } -> std::same_as<bool>;
	{ W::kFusesBandLimited } -> std::convertible_to<bool>;
};

/// A Fusable warp that can fuse with its feedback on, lagged (FeedbackPath::LAGGED): `fuse_fed_back(fusing)`
template <class W>
concept FusesFedBack = Fusable<W> && requires(const Fusing& fusing) { W::fuse_fed_back(fusing); };

} // namespace part_internal

namespace part_internal {

/// Whether @p setup is to be rendered at all this block
[[gnu::always_inline]] inline bool sounding(const OscillatorSetup* setup) {
	return setup != nullptr && setup->state != nullptr && !setup->gain.is_zero();
}

/// sounding(), for both oscillators: worked out once a block, as several things ask
[[gnu::always_inline]] inline std::array<bool, 2> sounding(const std::array<const OscillatorSetup*, 2>& oscillators) {
	return {sounding(oscillators[0]), sounding(oscillators[1])};
}

/// What a unit gets when no warper is on
constexpr Effects kNoEffects{};

/// Whether @p model is a smooth core (kSmoothCore): no edges, so nothing to band limit under FM
[[gnu::always_inline]] inline bool smooth(Model model) {
	bool is = false;
	with_row<CoreRows>(model, [&]<class C>() { is = kSmoothCore<C>; });
	return is;
}

/// Whether @p setup, given what the warpers left it, can go straight into the output (render_unit_into): no feedback
/// and no sync, and if it's FM'd, either nothing to band limit or no need to
[[gnu::always_inline]] inline bool plain(const OscillatorSetup& setup, const Effects& own) {
	return setup.feedback.is_zero() && own.resets.empty() && own.output_multiply.empty()
	       && (own.phase_offset.empty() || !setup.band_limit || smooth(setup.model));
}

/// What the warpers leave the oscillators
struct Warped {
	std::array<Effects, 2> own; ///< By oscillator
	/// By oscillator: the one warper on it, if it's to render in the oscillator's own pass (fused()), else null
	std::array<const WarperSetup*, 2> fused;
	std::array<uint32_t, 2> fused_increment; ///< Those warpers' increments
};

/// Whether warper @p w can render inside its target's own pass rather than ahead of it: a Fusable warp (FM, sync),
/// warped by nothing and with no feedback, the only warper on an oscillator that goes straight to the output
/// (plain()). Then what it does to its target is never stored, and it costs no pass of its own
[[gnu::always_inline]] inline bool fused(size_t w, const std::array<const OscillatorSetup*, 2>& oscillators,
                                         const std::array<bool, 2>& sounds, const std::array<WarperSetup, 2>& warpers,
                                         const std::array<uint32_t, 2>& increments) {
	const WarperSetup& setup = warpers[w];
	const WarperSetup& other = warpers[1 - w];
	if (setup.state == nullptr || setup.target == Target::WARP1) {
		return false;
	}
	if (w == 0 && other.type != WarpType::OFF && other.target == Target::WARP1) {
		return false; // warped by warper 2
	}
	if (other.type != WarpType::OFF && other.target == setup.target) {
		return false; // shares its target
	}
	const size_t o = setup.target == Target::OSC2 ? 1 : 0;
	const OscillatorSetup* target = oscillators[o];
	if (!sounds[o] || !target->feedback.is_zero()) {
		return false; // its target doesn't go straight to the output (plain())
	}
	const bool band_limited = target->band_limit && !smooth(target->model);
	bool fusable = false;
	with_row<WarpRows>(setup.type, [&]<class W>() {
		if constexpr (Fusable<W>) {
			// Fed back, only lagged, which can stream (each 4 samples reading the last 4's outputs)
			bool feedback_fuses = !W::feeds_back(setup.params);
			if constexpr (FusesFedBack<W>) {
				feedback_fuses = feedback_fuses || setup.feedback_path == FeedbackPath::LAGGED;
			}
			fusable = (W::kFusesBandLimited || !band_limited) && feedback_fuses && W::fusable(increments[w]);
		}
	});
	return fusable;
}

/// Whether warper @p w renders this block at all
[[gnu::always_inline]] inline bool active(size_t w, const std::array<WarperSetup, 2>& warpers) {
	const WarperSetup& setup = warpers[w];
	return setup.type != WarpType::OFF && setup.state != nullptr
	       && (w == 1 || setup.target != Target::WARP1); // warper 1 can't warp itself
}

/// The warpers' increments. A warper's pitch comes from its target's, so warper 1's comes first: warper 2's target
/// may be warper 1
[[gnu::always_inline]] inline std::array<uint32_t, 2>
warper_increments(const std::array<const OscillatorSetup*, 2>& oscillators, const std::array<WarperSetup, 2>& warpers) {
	auto oscillator_pitch = [&](Target target) {
		const OscillatorSetup* setup = oscillators[target == Target::OSC2 ? 1 : 0];
		return TargetPitch{setup != nullptr ? setup->increment : 0u};
	};
	const WarperSetup& warper1 = warpers[0];
	const WarperSetup& warper2 = warpers[1];
	const uint32_t warper1_increment = warper_increment(warper1, oscillator_pitch(warper1.target));
	const uint32_t warper2_increment = warper_increment(
	    warper2, warper2.target == Target::WARP1 ? TargetPitch{warper1_increment} : oscillator_pitch(warper2.target));
	return {warper1_increment, warper2_increment};
}

/// A warp that sets its target's pitch (sync: target_increment()) retunes it, once the warpers' own pitches are worked
/// out from the targets' as they were. An oscillator's retuned into a copy in @p retuned, @p tuned pointed at it (the
/// rest still at @p oscillators'); warper 1, by warper 2, in @p increments
[[gnu::always_inline]] inline void retune(const std::array<const OscillatorSetup*, 2>& oscillators,
                                          const std::array<WarperSetup, 2>& warpers,
                                          std::array<uint32_t, 2>& increments, std::array<OscillatorSetup, 2>& retuned,
                                          std::array<const OscillatorSetup*, 2>& tuned) {
	for (const size_t w : {size_t{1}, size_t{0}}) {
		const WarperSetup& setup = warpers[w];
		if (!active(w, warpers)) {
			continue;
		}
		with_row<WarpRows>(setup.type, [&]<class W>() {
			if constexpr (requires(TargetPitch target) { W::target_increment(target, setup.params); }) {
				if (setup.target == Target::WARP1) {
					increments[0] = W::target_increment(TargetPitch{increments[0]}, setup.params);
					return;
				}
				const size_t o = setup.target == Target::OSC2 ? 1 : 0;
				if (oscillators[o] == nullptr) {
					return;
				}
				retuned[o] = *oscillators[o];
				retuned[o].increment = W::target_increment(TargetPitch{oscillators[o]->increment}, setup.params);
				tuned[o] = &retuned[o];
			}
		});
	}
}

/// The warpers that render ahead of the oscillators (all but the fused() ones), rendered: what they leave each
/// oscillator. Out of line, so a part whose warpers are all fused carries none of this
[[gnu::noinline]] std::array<Effects, 2> render_warpers(const std::array<WarperSetup, 2>& warpers,
                                                        const std::array<uint32_t, 2>& increments,
                                                        const std::array<bool, 2>& is_fused, bool band_limit, size_t n,
                                                        float per_n, Scratch& scratch) {
	// What the warpers leave for each target, by Target
	std::array<EffectsBuilder, 3> effects{
	    EffectsBuilder{scratch.offsets[0], scratch.resets[0], scratch.multipliers[0], n},
	    EffectsBuilder{scratch.offsets[1], scratch.resets[1], scratch.multipliers[1], n},
	    EffectsBuilder{scratch.offsets[2], scratch.resets[2], scratch.multipliers[2], n},
	};

	// Render a warper's base shape (warped by what's been left for it) and hand its effect to its target
	auto render_warper = [&](size_t w, const Effects& warps) {
		const WarperSetup& setup = warpers[w];
		if (!active(w, warpers) || is_fused[w]) {
			return;
		}
		with_row<WarpRows>(setup.type, [&]<class W>() {
			using Core = typename W::Core;
			const BlockParams::Ramp feedback = W::feedback(setup.params);
			// A warp that can stream (FM), warped by nothing and with no feedback: its base shape goes straight into
			// its target's effects as it renders, never stored. The first warp to its target stores its offsets,
			// saving the zero fill
			if constexpr (Streamable<W>) {
				if (warps.phase_offset.empty() && warps.resets.empty() && !W::feeds_back(setup.params)) {
					bool add = false;
					uint32_t* offsets = effects[static_cast<size_t>(setup.target)].phase_offset_to_write(add).data();
					auto modulate = W::modulation(setup.params, per_n);
					PlainRamp none;
					const typename Core::Coeffs coeffs = Core::coeffs(setup.params);
					setup.state->held = stream_unit<Core>(coeffs, static_cast<int32_t>(n), increments[w], setup.params,
					                                      per_n, none, *setup.state, [&](int32_t i, auto samples) {
						                                      auto offset = modulate(samples);
						                                      if (add) {
							                                      offset = offset + decltype(offset)::Load(offsets + i);
						                                      }
						                                      offset.StoreTo(offsets + i);
					                                      });
					return;
				}
			}
			UnitOutput rendered{};
			rendered.samples = render_unit<Core>(scratch.warpers[w], static_cast<int32_t>(n), increments[w],
			                                     setup.params, feedback, setup.feedback_path, warps, band_limit,
			                                     *setup.state, scratch.phases, per_n, &rendered.track);
			W::publish(rendered, setup.params, effects[static_cast<size_t>(setup.target)]);
		});
	};
	render_warper(1, Effects{});
	render_warper(0, effects[static_cast<size_t>(Target::WARP1)].effects());
	return {effects[static_cast<size_t>(Target::OSC1)].effects(), effects[static_cast<size_t>(Target::OSC2)].effects()};
}

/// The oscillators that aren't plain (warped or fed back), rendered to float and mixed into @p out.
/// Oscillator 2 first, as the warpers' order. Out of line, as render_warpers()
/// @param warped What the warpers left the oscillators, or null if no warper's on
[[gnu::noinline]] void render_and_mix(const std::array<const OscillatorSetup*, 2>& oscillators, const Warped* warped,
                                      Buffer out, Output output, float per_n, Scratch& scratch) {
	const auto n = static_cast<int32_t>(out.size());
	std::array<const float*, 2> rendered{nullptr, nullptr};
	std::array<OutputGain, 2> gains{};
	for (const size_t o : {size_t{1}, size_t{0}}) {
		const OscillatorSetup* setup = oscillators[o];
		const Effects& effects = warped != nullptr ? warped->own[o] : kNoEffects;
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

/// render_fused() for a warper with its feedback on (FusesFedBack, lagged): its own loop, out of line, so the usual
/// one is compiled just as it was without it (in the same function, the other path cost it registers and spills)
template <OscillatorCore C, bool kAdd, class W>
[[gnu::noinline]] void render_fused_fed_back(int32_t* out, int32_t n, const OscillatorSetup& setup, OutputGain level,
                                             const WarperSetup& fused, uint32_t fused_increment, float per_n,
                                             uint32_t* record) {
	const typename C::Coeffs coeffs = C::coeffs(setup.params);
	const bool edged = !kSmoothCore<C> && setup.band_limit && C::edges(coeffs).count > 0;
	auto source = W::fuse_fed_back({.params = fused.params,
	                                .increment = fused_increment,
	                                .state = *fused.state,
	                                .target = *setup.state,
	                                .target_increment = setup.increment,
	                                .per_n = per_n,
	                                .n = n,
	                                .record = edged ? record : nullptr});
	render_unit_into<C, kAdd>(coeffs, out, n, setup.increment, setup.params, per_n, level, setup.band_limit, source,
	                          *setup.state);
	source.finish(n, *fused.state);
}

/// Oscillator @p setup straight into @p out (render_unit_into()), with warper @p fused rendered in the same pass: read
/// where the warp's phase source says
template <OscillatorCore C, bool kAdd>
[[gnu::always_inline]] inline void render_fused(int32_t* out, int32_t n, const OscillatorSetup& setup, OutputGain level,
                                                const WarperSetup& fused, uint32_t fused_increment, float per_n,
                                                uint32_t* record) {
	with_row<WarpRows>(fused.type, [&]<class W>() {
		if constexpr (Fusable<W>) {
			// Fed back (fused() only lets that through when its feedback's lagged): its own loop
			if constexpr (FusesFedBack<W>) {
				if (W::feeds_back(fused.params)) {
					render_fused_fed_back<C, kAdd, W>(out, n, setup, level, fused, fused_increment, per_n, record);
					return;
				}
			}
			// Where the target reads each sample, to band limit it from: only for a core with edges this block, when
			// it's band limited
			const typename C::Coeffs coeffs = C::coeffs(setup.params); // once, for this test and the render
			const bool edged = !kSmoothCore<C> && setup.band_limit && C::edges(coeffs).count > 0;
			auto source = W::fuse({.params = fused.params,
			                       .increment = fused_increment,
			                       .state = *fused.state,
			                       .target = *setup.state,
			                       .target_increment = setup.increment,
			                       .per_n = per_n,
			                       .n = n,
			                       .record = edged ? record : nullptr});
			render_unit_into<C, kAdd>(coeffs, out, n, setup.increment, setup.params, per_n, level, setup.band_limit,
			                          source, *setup.state);
			source.finish(n, *fused.state);
		}
	});
}

/// The oscillators into @p out, given what the warpers left them (@p warped, or null if no warper's on). @p sounds
/// is sounding(oscillators)
[[gnu::always_inline]] inline void render_oscillators(const std::array<const OscillatorSetup*, 2>& oscillators,
                                                      const std::array<bool, 2>& sounds, const Warped* warped,
                                                      Buffer out, Output output, float per_n, Scratch& scratch) {
	const size_t n = out.size();
	auto effects = [&](size_t o) -> const Effects& { return warped != nullptr ? warped->own[o] : kNoEffects; };

	// A plain oscillator goes straight into the output as it renders. Any other is rendered to float and mixed first,
	// as the first write decides whether the output is overwritten; then each plain one adds
	const std::array<bool, 2> is_plain{sounds[0] && plain(*oscillators[0], effects(0)),
	                                   sounds[1] && plain(*oscillators[1], effects(1))};
	const bool others = (sounds[0] && !is_plain[0]) || (sounds[1] && !is_plain[1]);
	bool add = output == Output::ADD;
	if (others || (!add && !is_plain[0] && !is_plain[1])) {
		render_and_mix(oscillators, warped, out, add ? Output::ADD : Output::REPLACE, per_n, scratch);
		add = true;
	}
	int32_t* raw = raw_view(out).data();
	for (const size_t o : {size_t{0}, size_t{1}}) {
		if (!is_plain[o]) {
			continue;
		}
		const OscillatorSetup& setup = *oscillators[o];
		const OutputGain level = OutputGain::from(setup.gain, per_n);
		const WarperSetup* fused = warped != nullptr ? warped->fused[o] : nullptr;
		const std::span<const uint32_t> offsets = effects(o).phase_offset;
		with_row<CoreRows>(setup.model, [&]<class C>() {
			const auto into = [&]<bool kAdd>() {
				const auto length = static_cast<int32_t>(n);
				if (fused != nullptr) {
					render_fused<C, kAdd>(raw, length, setup, level, *fused, warped->fused_increment[o], per_n,
					                      scratch.phases.data());
				}
				else if (!offsets.empty()) {
					render_unit_into<C, kAdd>(raw, length, setup.increment, setup.params, per_n, level,
					                          setup.band_limit, StoredOffsets{offsets.data()}, *setup.state);
				}
				else {
					render_unit_into<C, kAdd>(raw, length, setup.increment, setup.params, per_n, level,
					                          setup.band_limit, PlainRamp{}, *setup.state);
				}
			};
			if (add) {
				into.template operator()<true>();
			}
			else {
				into.template operator()<false>();
			}
		});
		add = true;
	}
}

/// render_part() with a warper on: the warpers that render ahead (render_warpers()), then the oscillators with what
/// they left, the fused warpers rendering in their targets' passes. Out of line, so the usual path (no warpers) makes
/// none of the effects at all
[[gnu::noinline]] void render_part_warped(const std::array<const OscillatorSetup*, 2>& oscillators,
                                          const std::array<WarperSetup, 2>& warpers, bool band_limit, Buffer out,
                                          Output output, float per_n, Scratch& scratch) {
	std::array<uint32_t, 2> increments = warper_increments(oscillators, warpers);
	std::array<OscillatorSetup, 2> retuned; // (only those retuned are filled in)
	std::array<const OscillatorSetup*, 2> tuned = oscillators;
	retune(oscillators, warpers, increments, retuned, tuned);
	const std::array<bool, 2> sounds = sounding(tuned);
	const bool fuse = testing::fuse_warpers;
	const std::array<bool, 2> is_fused{fuse && fused(0, tuned, sounds, warpers, increments),
	                                   fuse && fused(1, tuned, sounds, warpers, increments)};
	Warped warped{
	    .own = {kNoEffects, kNoEffects},
	    .fused = {nullptr, nullptr},
	    .fused_increment = {0, 0},
	};
	if ((active(0, warpers) && !is_fused[0]) || (active(1, warpers) && !is_fused[1])) {
		warped.own = render_warpers(warpers, increments, is_fused, band_limit, out.size(), per_n, scratch);
	}
	for (const size_t w : {size_t{0}, size_t{1}}) {
		if (is_fused[w]) {
			const size_t o = warpers[w].target == Target::OSC2 ? 1 : 0;
			warped.fused[o] = &warpers[w];
			warped.fused_increment[o] = increments[w];
		}
	}
	render_oscillators(tuned, sounds, &warped, out, output, per_n, scratch);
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
	render_oscillators(oscillators, sounding(oscillators), nullptr, out, output, per_n, scratch);
}

} // namespace deluge::dsp::fixed::analog
