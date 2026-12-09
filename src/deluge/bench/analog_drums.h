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
 *
 * Heavily based on Mutable Instruments' code, copyright 2013 Emilie Gillet (MIT License):
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy of this software and associated
 * documentation files (the "Software"), to deal in the Software without restriction, including without limitation
 * the rights to use, copy, modify, merge, publish, distribute, sublicense, and/or sell copies of the Software, and to
 * permit persons to whom the Software is furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in all copies or substantial portions of
 * the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO
 * THE WARRANTIES OF MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
 * AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT,
 * TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
 * SOFTWARE.
 */

#pragma once

#include "dsp/core/fixed_point.h"
#include "dsp/core/kernel.h"
#include "dsp/fixed/envelope/expo_decay.h"
#include "dsp/fixed/envelope/strike.h"
#include "dsp/fixed/filter/chamberlin_svf.h"
#include "dsp/fixed/filter/leaky_integrator.h"
#include "dsp/fixed/mix/dry_wet.h"
#include "dsp/fixed/osc/sine.h"
#include "dsp/fixed/osc/square_cluster.h"
#include "dsp/fixed/shaping/analog_drum_overdrive.h"
#include "dsp/fixed/shaping/clip.h"
#include "dsp/fixed/vca/multiply.h"
#include "dsp/fixed/voicing/analog_drum_voicing.h"

#include <algorithm>
#include <argon.hpp>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

/// @file
/// @brief MI's four drums assembled from the fixed drum kernels and analog_drum_voicing: the layer above the kernels,
/// written once for the bench and the reference specs (tests/unit/dsp/analog_drums_reference_spec.cpp). Each voice owns
/// its kernels' coefficients and states and steps them in one loop per sample, in MI's order; triggers land on their
/// sample through the kernels' trigger_at. Output is Q31, converted once from the Q27 resonator path after MI's final
/// clip.
///
/// Reused parts: the FM drum's crossfades are fixed::DryWetBlend; its envelope curve is tables::kExpoDecayCurve, MI's
/// own, since kDecaySmall4 is a different curve; its overdrive is MI's tanh(5x) table, since the library's tanh
/// drives only by powers of two; its sine is fixed::sine, four phases at a time.
namespace deluge::bench::analog_drum {

using dsp::EmptyBlock;
using dsp::f32;
using dsp::Q;
namespace fixed = dsp::fixed;

namespace detail {

/// MI's full scale at Q27, its CLIP's bound.
inline constexpr Q<27> kFullScale = dsp::q<27>(32767.0 / 32768.0);

/// @brief x / 16, floored to the 2^(t − 27) grid when @p t > 0: MI's `excitation >> 4` in its word.
[[nodiscard]] [[gnu::always_inline]] inline Q<27> sixteenth(Q<27> x, int t) {
	const Q<27> y = scale_shr_floor(x, 4);
	return t == 0 ? y : scale_shl_wrap(scale_shr_floor(y, t), t);
}

/// @brief @p x through Clip<27> at MI's full scale, one-sided or both.
template <fixed::ClipMode M>
[[nodiscard]] [[gnu::always_inline]] inline Q<27> clip(Q<27> x) {
	constexpr fixed::Clip<27>::Coefficients kClip{.ceiling = kFullScale, .mode = M};
	fixed::Clip<27>::State none{};
	return fixed::Clip<27>::step<M>(kClip, EmptyBlock{}, none, x);
}

/// @brief The drum's last stage: MI's CLIP, then the one conversion from the Q27 resonator path to Q31.
[[nodiscard]] [[gnu::always_inline]] inline Q<31> output(Q<27> x) {
	return as_wrap<Q<31>>(clip<fixed::ClipMode::BIPOLAR>(x));
}

} // namespace detail

/// @brief Every truncate_bits in @p s cleared: the precise kernels, for the tier-1 checks.
inline fixed::analog_drum::BassDrumSettings precise(fixed::analog_drum::BassDrumSettings s) {
	for (auto* k : {&s.pulse_up, &s.pulse_down, &s.pedestal_gate, &s.attack_gate}) {
		k->truncate_bits = 0;
	}
	s.resonator.truncate_bits = 0;
	s.resonator_attack.truncate_bits = 0;
	s.tone.truncate_bits = 0;
	return s;
}
inline fixed::analog_drum::SnareDrumSettings precise(fixed::analog_drum::SnareDrumSettings s) {
	for (auto* k : {&s.ex1_up, &s.ex1_down, &s.ex2, &s.noise_env}) {
		k->truncate_bits = 0;
	}
	for (auto* k : {&s.body1, &s.body2, &s.noise}) {
		k->truncate_bits = 0;
	}
	return s;
}
inline fixed::analog_drum::HatSettings precise(fixed::analog_drum::HatSettings s) {
	s.vca.truncate_bits = 0;
	s.noise.truncate_bits = 0;
	s.coloration.truncate_bits = 0;
	return s;
}

/// @brief MI's bass drum: three pulses and a pedestal into a punchy band-pass, shifted up 17 semitones for the
/// attack's 4 ms, then the tone filter.
class BassDrum {
public:
	explicit BassDrum(const fixed::analog_drum::BassDrumSettings& s)
	    : up_{fixed::Strike::coefficients(s.pulse_up)}, down_{fixed::Strike::coefficients(s.pulse_down)},
	      pedestal_{fixed::Strike::coefficients(s.pedestal_gate)}, attack_{fixed::Strike::coefficients(s.attack_gate)},
	      body_{fixed::ChamberlinSvf<1>::coefficients(s.resonator)},
	      body_attack_{fixed::ChamberlinSvf<1>::coefficients(s.resonator_attack)},
	      tone_{fixed::LeakyIntegrator::coefficients(s.tone)}, up_level_{s.up_level}, down_level_{s.down_level},
	      attack_level_{s.attack_level} {}

	/// @brief A hit on sample @p offset of the next render.
	void trigger_at(uint32_t offset) {
		fixed::Strike::trigger_at(up_, up_state_, offset, up_level_);
		fixed::Strike::trigger_at(down_, down_state_, offset, down_level_);
		fixed::Strike::trigger_at(pedestal_, pedestal_state_, offset, Q<27>{});
		fixed::Strike::trigger_at(attack_, attack_state_, offset, attack_level_);
	}

	/// @brief The next out.size() samples, Q31.
	void render(std::span<Q<31>> out) {
		const EmptyBlock b{};
		for (Q<31>& y : out) {
			Q<27> excitation = fixed::Strike::step(up_, b, up_state_);
			// The pedestal gate's pedestal covers pulse_down's wait and its firing sample.
			excitation = add_sat(excitation, fixed::Strike::step(pedestal_, b, pedestal_state_));
			excitation = add_sat(excitation, fixed::Strike::step(down_, b, down_state_));
			(void)fixed::Strike::step(attack_, b, attack_state_);
			const auto& body = fixed::Strike::pending(attack_state_) ? body_attack_ : body_;
			const Q<27> resonance =
			    fixed::ChamberlinSvf<1>::step<fixed::ChamberlinSvfMode::BAND>(body, b, body_state_, excitation);
			const Q<27> drive = add_sat(detail::sixteenth(excitation, body.truncate_bits), resonance);
			const Q<27> toned = fixed::LeakyIntegrator::step(tone_, b, tone_state_, drive);
			y = detail::output(toned);
		}
	}

private:
	fixed::Strike::Coefficients up_, down_, pedestal_, attack_;
	fixed::ChamberlinSvf<1>::Coefficients body_, body_attack_;
	fixed::LeakyIntegrator::Coefficients tone_;
	Q<27> up_level_, down_level_, attack_level_;
	fixed::Strike::State up_state_{}, down_state_{}, pedestal_state_{}, attack_state_{};
	fixed::ChamberlinSvf<1>::State body_state_{};
	fixed::LeakyIntegrator::State tone_state_{};
};

/// @brief MI's snare: two struck bodies an octave apart and a band of the owner's noise under its own envelope.
class SnareDrum {
public:
	explicit SnareDrum(const fixed::analog_drum::SnareDrumSettings& s)
	    : ex1_up_{fixed::Strike::coefficients(s.ex1_up)}, ex1_down_{fixed::Strike::coefficients(s.ex1_down)},
	      ex2_{fixed::Strike::coefficients(s.ex2)}, noise_env_{fixed::Strike::coefficients(s.noise_env)},
	      body1_{fixed::ChamberlinSvf<1>::coefficients(s.body1)},
	      body2_{fixed::ChamberlinSvf<1>::coefficients(s.body2)},
	      noise_{fixed::ChamberlinSvf<1>::coefficients(s.noise)}, settings_{s} {}

	void trigger_at(uint32_t offset) {
		fixed::Strike::trigger_at(ex1_up_, ex1_up_state_, offset, settings_.ex1_up_level);
		fixed::Strike::trigger_at(ex1_down_, ex1_down_state_, offset, settings_.ex1_down_level);
		fixed::Strike::trigger_at(ex2_, ex2_state_, offset, settings_.ex2_level);
		fixed::Strike::trigger_at(noise_env_, noise_env_state_, offset, settings_.noise_level);
	}

	/// @brief The next out.size() samples, Q31, from as many samples of noise (Q27; MI's is full-scale white).
	void render(std::span<Q<31>> out, std::span<const Q<27>> noise) {
		const EmptyBlock b{};
		const fixed::Multiply<27>::Coefficients mul{};
		fixed::Multiply<27>::State none{};
		for (std::size_t i = 0; i < out.size(); ++i) {
			const Q<27> e1 = add_sat(fixed::Strike::step(ex1_up_, b, ex1_up_state_),
			                         fixed::Strike::step(ex1_down_, b, ex1_down_state_));
			const Q<27> body1 =
			    add_sat(fixed::ChamberlinSvf<1>::step<fixed::ChamberlinSvfMode::BAND>(body1_, b, body1_state_, e1),
			            detail::sixteenth(e1, body1_.truncate_bits));
			const Q<27> e2 = fixed::Strike::step(ex2_, b, ex2_state_);
			const Q<27> body2 =
			    add_sat(fixed::ChamberlinSvf<1>::step<fixed::ChamberlinSvfMode::BAND>(body2_, b, body2_state_, e2),
			            detail::sixteenth(e2, body2_.truncate_bits));
			const Q<27> band =
			    fixed::ChamberlinSvf<1>::step<fixed::ChamberlinSvfMode::BAND>(noise_, b, noise_state_, noise[i]);
			const Q<27> envelope = fixed::Strike::step(noise_env_, b, noise_env_state_);
			Q<27> sd = fixed::Multiply<27>::step(mul, b, none, body1, settings_.gain1);
			sd = add_sat(sd, fixed::Multiply<27>::step(mul, b, none, body2, settings_.gain2));
			sd = add_sat(sd, fixed::Multiply<27>::step(mul, b, none, envelope, band));
			out[i] = detail::output(sd);
		}
	}

private:
	fixed::Strike::Coefficients ex1_up_, ex1_down_, ex2_, noise_env_;
	fixed::ChamberlinSvf<1>::Coefficients body1_, body2_, noise_;
	fixed::analog_drum::SnareDrumSettings settings_;
	fixed::Strike::State ex1_up_state_{}, ex1_down_state_{}, ex2_state_{}, noise_env_state_{};
	fixed::ChamberlinSvf<1>::State body1_state_{}, body2_state_{}, noise_state_{};
};

/// @brief MI's hat: six squares through a band-pass, a one-sided VCA, and a high-pass.
class Hat {
public:
	explicit Hat(const fixed::analog_drum::HatSettings& s)
	    : metal_{fixed::SquareCluster<6>::coefficients(s.metal)},
	      noise_{fixed::ChamberlinSvf<2>::coefficients(s.noise)},
	      coloration_{fixed::ChamberlinSvf<2>::coefficients(s.coloration)}, vca_{fixed::Strike::coefficients(s.vca)},
	      vca_level_{s.vca_level} {}

	void trigger_at(uint32_t offset) { fixed::Strike::trigger_at(vca_, vca_state_, offset, vca_level_); }

	void render(std::span<Q<31>> out) {
		const EmptyBlock b{};
		const fixed::Multiply<27>::Coefficients mul{};
		fixed::Multiply<27>::State none{};
		for (Q<31>& y : out) {
			const Q<27> metal = fixed::SquareCluster<6>::step(metal_, b, metal_state_);
			const Q<27> band =
			    fixed::ChamberlinSvf<2>::step<fixed::ChamberlinSvfMode::BAND>(noise_, b, noise_state_, metal);
			// The 808's VCA passes only the positive half.
			const Q<27> positive = detail::clip<fixed::ClipMode::UNIPOLAR>(band);
			const Q<27> envelope = fixed::Strike::step(vca_, b, vca_state_);
			const Q<27> vca =
			    detail::clip<fixed::ClipMode::BIPOLAR>(fixed::Multiply<27>::step(mul, b, none, envelope, positive));
			const Q<27> high =
			    fixed::ChamberlinSvf<2>::step<fixed::ChamberlinSvfMode::HIGH>(coloration_, b, coloration_state_, vca);
			y = detail::output(add_sat(high, high));
		}
	}

private:
	fixed::SquareCluster<6>::Coefficients metal_;
	fixed::ChamberlinSvf<2>::Coefficients noise_, coloration_;
	fixed::Strike::Coefficients vca_;
	Q<27> vca_level_;
	fixed::SquareCluster<6>::State metal_state_{};
	fixed::ChamberlinSvf<2>::State noise_state_{}, coloration_state_{};
	fixed::Strike::State vca_state_{};
};

/// @brief MI's FM drum: a sine whose pitch is the base plus an FM envelope, a 20 ms click envelope and its own last
/// output, updated every 4 samples on MI's grid; then noise, an amplitude envelope and overdrive. Q31 throughout.
/// @details The grid is MI's: the pitch updates on the samples ≡ 3 (mod 4) counted from the voice's first, and that
/// sample and the next three share an increment, across render calls. A group whose four samples lie in one render
/// and hold no trigger evaluates its sines in one call of the four-phase fixed::sine; any other sample evaluates its
/// own. A trigger restarts the envelopes and the phase on its sample; the pitch waits for the grid.
class FmDrum {
public:
	explicit FmDrum(const fixed::analog_drum::FmDrumSettings& s)
	    : am_{fixed::ExpoDecay::coefficients(s.am)}, fm_{fixed::ExpoDecay::coefficients(s.fm)},
	      aux_{fixed::ExpoDecay::coefficients(s.aux)}, noise_{fixed::DryWetBlend::coefficients({.level = s.noise})},
	      overdrive_{fixed::DryWetBlend::coefficients({.level = s.overdrive})}, settings_{s}, rate_{s.am.sample_rate} {}

	void trigger_at(uint32_t offset) {
		fixed::ExpoDecay::trigger_at(am_state_, offset);
		fixed::ExpoDecay::trigger_at(fm_state_, offset);
		fixed::ExpoDecay::trigger_at(aux_state_, offset);
		const uint32_t in = offset + 1U;
		if (reset_in_[0] == 0 || reset_in_[0] == in) {
			reset_in_[0] = in;
		}
		else if (in < reset_in_[0]) {
			reset_in_[1] = reset_in_[0];
			reset_in_[0] = in;
		}
		else {
			reset_in_[1] = in;
		}
	}

	/// @brief The increment the last sample advanced by.
	[[nodiscard]] uint32_t increment() const { return increment_; }

	/// @brief The next out.size() samples, from as many of the owner's noise (Q31; MI's is full-scale white).
	void render(std::span<Q<31>> out, std::span<const Q<31>> noise) {
		const EmptyBlock b{};
		const fixed::Multiply<31>::Coefficients mul{};
		fixed::Multiply<31>::State none{};
		fixed::DryWetBlend::State blend{};
		for (std::size_t i = 0; i < out.size(); ++i) {
			if (reset_in_[0] > 0) {
				--reset_in_[0];
				reset_in_[1] -= reset_in_[1] > 0 ? 1U : 0U;
				if (reset_in_[0] == 0) {
					phase_ = settings_.start_phase;
					reset_in_[0] = reset_in_[1];
					reset_in_[1] = 0;
					cached_ = 0;
				}
			}
			const Q<31> fm = fixed::ExpoDecay::step(fm_, b, fm_state_);
			const Q<31> aux = fixed::ExpoDecay::step(aux_, b, aux_state_);
			if (grid_ == 3) {
				update_increment(fm, aux);
				const bool reset_inside =
				    (reset_in_[0] > 0 && reset_in_[0] <= 3) || (reset_in_[1] > 0 && reset_in_[1] <= 3);
				cached_ = 0;
				if (i + 4 <= out.size() && !reset_inside) {
					const Argon<uint32_t> phases =
					    Argon<uint32_t>{phase_}.MultiplyAdd(Argon<uint32_t>{1U, 2U, 3U, 4U}, increment_);
					fixed::sine(phases).StoreTo(sines_.data());
					cached_ = 4;
				}
			}
			grid_ = (grid_ + 1U) & 3U;
			phase_ += increment_;
			Q<31> y{};
			if (cached_ > 0) {
				// Boundary: fixed::sine returns its four lanes as raw Q31 words.
				y = Q<31>::from_raw(sines_[4U - cached_]);
				--cached_;
			}
			else {
				std::array<int32_t, 4> one{};
				fixed::sine(Argon<uint32_t>{phase_}).StoreTo(one.data());
				// Boundary: as above, one lane of the four.
				y = Q<31>::from_raw(one[0]);
			}
			if (settings_.noise > Q<31>{}) {
				y = fixed::DryWetBlend::step<fixed::DryWetBlend::Mode::BLEND>(noise_, b, blend, y, noise[i]);
			}
			y = fixed::Multiply<31>::step(mul, b, none, y, fixed::ExpoDecay::step(am_, b, am_state_));
			if (settings_.overdrive > Q<31>{}) {
				y = fixed::DryWetBlend::step<fixed::DryWetBlend::Mode::BLEND>(overdrive_, b, blend, y,
				                                                              fixed::analog_drum_overdrive(y));
			}
			previous_ = y;
			out[i] = y;
		}
	}

private:
	void update_increment(Q<31> fm, Q<31> aux) {
		// MI's pitch word, 1/128 semitone, as MI sums it: base + fm_env · amount ≫ 16 + aux_env · strength ≫ 15
		// + previous ≫ 6, each term floored, the envelopes and the output at MI's 16 bits; held below note 128.
		const auto base = static_cast<int32_t>(std::lround(settings_.base_note * 128.F));
		const auto amount = static_cast<int32_t>(std::lround(settings_.fm_amount * 128.F));
		const auto strength = static_cast<int32_t>(std::lround(settings_.aux_strength * 64.F));
		// Boundary: MI's pitch sums integer words; the envelopes and the output enter it at MI's 16 bits.
		const int32_t fm16 = fm.raw() >> 15;
		const int32_t aux16 = aux.raw() >> 15;
		const int32_t previous16 = previous_.raw() >> 16;
		const int32_t pitch = base + ((fm16 * amount) >> 16) + ((aux16 * strength) >> 15) + (previous16 >> 6);
		const f32 note = static_cast<f32>(std::min(pitch, 16383)) / 128.F;
		// Held to Nyquist: at rates below MI's top note (13.3 kHz) the turn per sample would pass the word.
		const f32 turns = std::min(fixed::analog_drum::note_hz(note) / rate_, 0.5F);
		increment_ = static_cast<uint32_t>(turns * 4294967296.F);
	}

	fixed::ExpoDecay::Coefficients am_, fm_, aux_;
	fixed::DryWetBlend::Coefficients noise_, overdrive_;
	fixed::analog_drum::FmDrumSettings settings_;
	f32 rate_;
	fixed::ExpoDecay::State am_state_{}, fm_state_{}, aux_state_{};
	std::array<uint32_t, 2> reset_in_{};
	uint32_t phase_ = 0;
	uint32_t increment_ = 0;
	uint32_t grid_ = 0;
	uint32_t cached_ = 0;
	std::array<int32_t, 4> sines_{};
	Q<31> previous_{};
};

/// @brief @p n samples of @p voice, hit on each of @p triggers (ascending sample indices), in blocks of @p block; the
/// snare reads @p noise (one sample per output sample).
template <class Voice, class Noise = Q<27>>
std::vector<Q<31>> render(Voice& voice, std::span<const uint32_t> triggers, std::size_t n,
                          std::span<const Noise> noise = {}, std::size_t block = 128) {
	std::vector<Q<31>> out(n);
	std::size_t next = 0;
	for (std::size_t at = 0; at < n; at += block) {
		const std::size_t size = std::min(block, n - at);
		while (next < triggers.size() && triggers[next] < at + size) {
			voice.trigger_at(static_cast<uint32_t>(triggers[next] - at));
			++next;
		}
		if constexpr (requires { voice.render(std::span{out}.subspan(at, size), noise.subspan(at, size)); }) {
			voice.render(std::span{out}.subspan(at, size), noise.subspan(at, size));
		}
		else {
			voice.render(std::span{out}.subspan(at, size));
		}
	}
	return out;
}

} // namespace deluge::bench::analog_drum
