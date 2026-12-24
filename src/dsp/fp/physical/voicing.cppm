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
/// @brief The physical-modelling voicing layer: Mutable Instruments' knob curves (structure, brightness, damping,
/// position) turned into the kernels' physical settings, once per block, in scalar code.
/// @details Heavily based on Mutable Instruments' code, copyright 2015 Emilie Gillet (MIT License): MI's
/// resonator.cc (`Resonator::ComputeFilters` and the amplitudes `Process` draws), string.cc and part.cc, and the tables
/// MI's resources/lookup_tables.py generates. The sample rate is an argument, so the device voices at 44.1 kHz and
/// the character check at MI's 48 kHz. MI's tables are regenerated from their formulas by @ref build_tables
/// (voicing.cpp), not copied.
export module deluge.dsp.fp.physical:voicing;

import std.compat;
import deluge.dsp.core;
import :modal_bank;

export namespace deluge::dsp::fp::voicing {

/// @brief Builds MI's tables from their formulas, once (later calls return at once). Call it at boot, off the audio
/// tier, as build_saw_bands is called, before any curve below or any voicing.
void build_tables();

/// @brief MI's stiffness curve over structure in [0, 1] (lut_stiffness, interpolated as MI's Interpolate does):
/// negative below 0.25 (partials compressed), 0 to 0.3, then exponential to 0.9 and a raised cosine to 2.
[[nodiscard]] f32 stiffness_curve(f32 structure);

/// @brief 10^(4x) for x in [0, 1] (lut_4_decades, interpolated).
[[nodiscard]] f32 four_decades(f32 x);

/// @brief The phase delay, as a fraction of a period, of a Q-0.5 low-pass whose cutoff is @p cutoff_semitones above
/// the frequency: atan(2^(−s/12))/π (lut_svf_shift, interpolated, s in [0, 256]).
[[nodiscard]] f32 svf_shift(f32 cutoff_semitones);

/// @brief 2^(@p semitones/12), libm-free (stmlib's SemitonesToRatio, computed rather than looked up).
[[nodiscard]] f32 semitones_to_ratio(f32 semitones);

/// @brief Equal-power stereo placement for @p spread in [0, 1]: {cos θ, sin θ} at θ = (1 − spread)·π/4, so spread 1 is
/// {1, 0} (hard sides) and spread 0 {√½, √½} (centred).
struct SpreadGains {
	f32 near; ///< The mode's own side.
	f32 far;  ///< The other side.
};
[[nodiscard]] SpreadGains spread_gains(f32 spread);

/// @brief MI's knobs for a modal resonator, each in [0, 1] (NaN takes 0).
struct ModalKnobs {
	f32 sample_rate = 44100.f;   ///< Hz.
	f32 frequency_hz = 220.f;    ///< The fundamental, Hz.
	f32 structure = 0.25f;       ///< Inharmonicity: below 0.25 compressed, 0.25–0.3 harmonic, above stretched.
	f32 brightness = 0.5f;       ///< How long the upper modes ring against the lower.
	f32 damping = 0.5f;          ///< How long every mode rings.
	f32 position = 0.5f;         ///< The excitation point, which shapes the modes' amplitudes.
	f32 spread = 1.f;            ///< 0: every mode centred; 1: even modes left, odd right (MI's out and aux).
	std::size_t resolution = 64; ///< Modes computed, rounded down to even (MI's set_resolution).
};

} // namespace deluge::dsp::fp::voicing

namespace deluge::dsp::fp::voicing::detail {
/// @p x clamped to [0, 1]; NaN takes 0.
[[nodiscard]] inline f32 unit(f32 x) {
	return std::min(x >= 0.f ? x : 0.f, 1.f);
}
} // namespace deluge::dsp::fp::voicing::detail

export namespace deluge::dsp::fp::voicing {

/// @brief MI's modal resonator voicing over ModalBank<M>'s settings (`Resonator::ComputeFilters` and the amplitudes its
/// `Process` draws): the stretched partial series, each mode's Q (MI's 1 + f·q, q from damping, falling mode by mode
/// by the brightness-set loss), the 0.49 ceiling and the active count (even, as MI processes modes in pairs), and
/// each mode's amplitude from the position's cosine recurrence, times MI's 0.125 input scale, placed by the spread.
/// @details Q is scaled by fs/48000, so that a mode's decay in seconds is MI's at any rate: its decay in samples is
/// Q/(π·f), and f is normalised to fs. Modes from the active count up have zero gains.
template <std::size_t M>
void modal_voicing(const ModalKnobs& k, typename ModalBank<M>::Settings& out) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	const f32 fs = k.sample_rate >= 1000.f ? k.sample_rate : 1000.f;
	const f32 f0 = std::min(k.frequency_hz >= 0.f ? k.frequency_hz : 0.f, fs * 0.49f) / fs;
	const f32 structure = detail::unit(k.structure);
	const f32 damping = detail::unit(k.damping);
	f32 stiffness = stiffness_curve(structure);
	f32 harmonic = f0;
	f32 stretch_factor = 1.f;
	f32 q = 500.f * four_decades(damping) * (fs / 48000.f);
	f32 brightness_attenuation = 1.f - structure;
	brightness_attenuation *= brightness_attenuation;
	brightness_attenuation *= brightness_attenuation;
	brightness_attenuation *= brightness_attenuation;
	const f32 brightness = detail::unit(k.brightness) * (1.f - (0.2f * brightness_attenuation));
	f32 q_loss = (brightness * (2.f - brightness) * 0.85f) + 0.15f;
	const f32 q_loss_damping_rate = structure * (2.f - structure) * 0.1f;
	const std::size_t limit = std::min(M, k.resolution - (k.resolution & 1U));
	std::size_t num_modes = 0;
	for (std::size_t i = 0; i < limit; ++i) {
		f32 partial = harmonic * stretch_factor;
		if (partial >= 0.49f) {
			partial = 0.49f;
		}
		else {
			num_modes = i + 1;
		}
		out.modes[i].frequency = partial;
		out.modes[i].q = 1.f + (partial * q);
		stretch_factor += stiffness;
		// MI: a negative stiffness shrinks faster, so the partials never fold below zero; a positive one adds a few
		// extra partials at the top.
		stiffness *= stiffness < 0.f ? 0.93f : 0.98f;
		q_loss += q_loss_damping_rate * (1.f - q_loss);
		harmonic += f0;
		q *= q_loss;
	}
	out.active = std::min(num_modes + (num_modes & 1U), limit);

	// The amplitudes: stmlib's CosineOscillator in its approximate form at the position, one Next() per mode.
	f32 frequency = detail::unit(k.position) - 0.25f;
	f32 sign = 16.f;
	if (frequency < 0.f) {
		frequency = -frequency;
	}
	else if (frequency > 0.5f) {
		frequency -= 0.5f;
	}
	else {
		sign = -16.f;
	}
	const f32 coefficient = sign * frequency * (1.f - (2.f * frequency));
	f32 y1 = coefficient * 0.25f;
	f32 y0 = 0.5f;
	const SpreadGains placement = spread_gains(k.spread);
	for (std::size_t i = 0; i < M; ++i) {
		f32 left = 0.f;
		f32 right = 0.f;
		if (i < out.active) {
			const f32 temp = y0;
			y0 = (coefficient * y0) - y1;
			y1 = temp;
			const f32 gain = (temp + 0.5f) * 0.125f;
			left = gain * (i % 2 == 0 ? placement.near : placement.far);
			right = gain * (i % 2 == 0 ? placement.far : placement.near);
		}
		if (i >= limit) {
			out.modes[i].frequency = 0.49f;
			out.modes[i].q = 1.f;
		}
		out.modes[i].gain_left = left;
		out.modes[i].gain_right = right;
	}
}

/// @brief One 4·P-mode resonator's settings as four P-mode lanes, for Bank<ModalBank<P>, 4, mix::Sum>: mode i to lane
/// i mod 4, slot i / 4; each lane's active count the active modes it holds.
template <std::size_t P>
void deinterleave_modes(const typename ModalBank<P * 4>::Settings& in,
                        std::array<typename ModalBank<P>::Settings, 4>& lanes) {
	for (std::size_t i = 0; i < P * 4; ++i) {
		lanes[i % 4].modes[i / 4] = {.frequency = in.modes[i].frequency,
		                             .q = in.modes[i].q,
		                             .gain_left = in.modes[i].gain_left,
		                             .gain_right = in.modes[i].gain_right};
	}
	for (std::size_t l = 0; l < 4; ++l) {
		lanes[l].active = in.active > l ? (in.active - l + 3) / 4 : 0;
	}
}

/// @brief MI's knobs for a string, each in [0, 1] (NaN takes 0).
struct StringKnobs {
	f32 sample_rate = 44100.f; ///< Hz.
	f32 frequency_hz = 220.f;  ///< The fundamental, Hz.
	f32 structure = 0.25f;     ///< Dispersion: below 0.24 a curved bridge, 0.24–0.26 none, above stiffness.
	f32 brightness = 0.5f;     ///< The loop's brightness.
	f32 damping = 0.5f;        ///< How long the string rings; from 0.95 it rings on.
	f32 position = 0.5f;       ///< The pickup's position along the string.
	/// Every voice in DISPERSION mode, even at zero dispersion (where it sounds as PLAIN, to the bit): a Poly runs one
	/// mode on every lane, so an owner whose voices differ in structure sets this.
	bool every_voice_disperses = false;
};

/// @brief MI's string voicing over fp::String's settings: `String::ProcessInternal`'s block-rate part (the rt60 and
/// per-period loss, brightness², the noise filter, the damping cutoff and the loop low-pass's frequency, the crossfade
/// to infinite decay from damping 0.95, the delay compensation from the SVF shift, the pickup position clamped to
/// 0.5 − 0.98·|p − 0.5|) and part.cc's structure → dispersion. DISPERSION mode whenever the dispersion is not 0, or
/// always when `every_voice_disperses` (a Poly's lanes share one mode).
/// @details The rt60 is 0.07·2^(8·d(2 − d))·fs samples, so in seconds it is MI's at any rate; the loss per step is
/// 2^(max(−120·period/(src_ratio·rt60), −127)/12). @p out's line_length is the owner's and is kept.
template <class Settings>
void string_voicing(const StringKnobs& k, Settings& out) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	const f32 fs = k.sample_rate >= 1000.f ? k.sample_rate : 1000.f;
	const f32 frequency = std::min(std::max(k.frequency_hz >= 0.f ? k.frequency_hz : 0.f, 1.f), fs * 0.25f) / fs;
	const f32 structure = detail::unit(k.structure);
	const f32 knob_brightness = detail::unit(k.brightness);
	const f32 damping = detail::unit(k.damping);

	f32 dispersion = 0.f;
	if (structure < 0.24f) {
		dispersion = (structure - 0.24f) * 4.166f;
	}
	else if (structure > 0.26f) {
		dispersion = (structure - 0.26f) * 1.35135f;
	}

	const f32 delay = std::min(std::max(1.f / frequency, 4.f), out.line_length - 4.f);
	f32 src_ratio = delay * frequency;
	if (src_ratio >= 0.9999f) {
		src_ratio = 1.f;
	}
	const f32 lf_damping = damping * (2.f - damping);
	const f32 rt60 = 0.07f * semitones_to_ratio(lf_damping * 96.f) * fs;
	const f32 rt60_base_2_12 = std::max(-120.f * delay / src_ratio / rt60, -127.f);
	f32 damping_coefficient = semitones_to_ratio(rt60_base_2_12);
	f32 brightness = knob_brightness * knob_brightness;
	const f32 noise_filter = semitones_to_ratio((knob_brightness - 1.f) * 48.f);
	f32 damping_cutoff = std::min(24.f + (damping * damping * 48.f) + (knob_brightness * knob_brightness * 24.f), 84.f);
	f32 damping_f = std::min(frequency * semitones_to_ratio(damping_cutoff), 0.499f);
	// Crossfade to infinite decay.
	if (damping >= 0.95f) {
		const f32 to_infinite = 20.f * (damping - 0.95f);
		damping_coefficient += to_infinite * (1.f - damping_coefficient);
		brightness += to_infinite * (1.f - brightness);
		damping_f += to_infinite * (0.4999f - damping_f);
		damping_cutoff += to_infinite * (128.f - damping_cutoff);
	}
	out.frequency = frequency;
	out.damping = damping_coefficient;
	out.brightness = brightness;
	out.loop_cutoff = damping_f;
	out.delay_compensation = 1.f - svf_shift(damping_cutoff);
	out.dispersion = dispersion;
	out.position = 0.5f - (0.98f * std::fabs(detail::unit(k.position) - 0.5f));
	out.noise_filter = noise_filter;
	out.dc_pole = 1.f - (20.f / fs);
	using Mode = decltype(out.mode);
	out.mode = (dispersion != 0.f || k.every_voice_disperses) ? Mode::DISPERSION : Mode::PLAIN;
}

} // namespace deluge::dsp::fp::voicing
