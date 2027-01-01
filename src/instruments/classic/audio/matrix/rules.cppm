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

module;

#include "plugin/types/param.h"

/// @file
/// @brief The instrument's patching rules, as data: for each patched param, the chain that combines its cables, the
/// curve that shapes the result, the format its final value is in and the neutral and reach the curve and the preset
/// are built on; for each cable, how it reads its source and shapes its depth.
///
/// Formats: a neutral is the param's final word read at Q0.31 (the curves' arithmetic is the same for every format);
/// a reach is Q1.30 and positive; a combination is Q2.29 (2^29 is one).
export module deluge.instruments.classic.audio.matrix:rules;

import std.compat;
import deluge.dsp.core;
import deluge.dsp.fixed.curves;
import deluge.dsp.fixed.sample_format;
import deluge.instruments.classic.params;
import deluge.instruments.classic.patch;

export namespace deluge::instruments::classic::audio::matrix {

/// @brief Which of the two planes a patched param lives in: each voice's, or the whole sound's.
enum class Scope : uint8_t { Voice, Sound };

/// @brief How a destination combines its cables.
enum class ChainKind : uint8_t {
	Multiply, ///< a product of (1 + cable) terms, the preset first (volume and linear params)
	Add,      ///< a saturating sum, the preset last (hybrid and exp params)
	Depth,    ///< a product without the range step: a cable's depth, read by the cables it controls
};

/// @brief What an add chain does with its cables' sum before the preset joins it.
enum class CableSum : uint8_t {
	AsIs,
	Doubled, ///< doubled, saturating: a position whose full-depth cable reaches end to end from any preset
};

/// @brief How a cable's depth is shaped before it scales the source.
enum class DepthMode : uint8_t {
	Plain,
	Squared,              ///< (d >> 15) · (d >> 16), keeping d's sign: small depths stay small
	SquaredPitchVelocity, ///< squared, then scaled so velocity's steps are semitones
	SquaredPitchOther,    ///< squared, then scaled to three octaves
};

/// @brief How a cable reads its source.
enum class Conversion : uint8_t {
	AsIs,              ///< a bipolar cable, Y, or aftertouch read unipolar
	Unipolar,          ///< v / 2 + (2^31 - 1) / 2, rounding toward zero
	AftertouchBipolar, ///< (v - (2^31 - 1) / 2) · 2
	AftertouchDepth,   ///< (v - 2^30) << 1: aftertouch on a depth cable, whatever its polarity
};

/// @brief Whether a cable patches a param or another cable's depth.
enum class CableRole : uint8_t { Param, Depth };

/// @brief The format a param's final value is in.
enum class Format : uint8_t {
	Q31,            ///< a level, a position or a pan
	Q29,            ///< the filters' resonance and morph: 2^29 is one
	Q27,            ///< the post-FX and post-reverb volumes: 2^27 is unity
	Q24,            ///< a pitch or rate factor: 2^24 is unison
	PhaseIncrement, ///< UQ0.32, a phase increment: one cycle is 2^32
	StageRate,      ///< an envelope stage's position step a sample, an integer: 2^23 is a stage
};

/// @brief How many patched params the instrument has: the runtime keeps their final values by this index.
inline constexpr std::size_t kNumPatched = params::kParamBlocks[0].count;

/// @brief How many sources a scope's plane holds: every source for a voice, the sound-wide ones for the sound.
template <Scope S>
inline constexpr std::size_t kSources = S == Scope::Voice ? std::size_t{patch::kNumPatchSources}
                                                          : std::size_t{std::to_underlying(patch::kFirstLocalSource)};

/// @brief How many per-voice patched params the instrument has: the runtime keeps them first.
inline constexpr std::size_t kVoiceParams = params::runtime_index(params::kFirstGlobalParam);

/// @brief How many patched params a scope's plane holds: the runtime keeps the per-voice ones first.
template <Scope S>
inline constexpr std::size_t kParams = S == Scope::Voice ? kVoiceParams : kNumPatched - kVoiceParams;

/// @brief One patched param's rules.
struct ParamRules {
	ChainKind chain{ChainKind::Multiply};
	dsp::fixed::ParamCurve curve{dsp::fixed::ParamCurve::LINEAR};
	CableSum sum{CableSum::AsIs};
	dsp::Q<31> neutral{};                ///< the final word a zero combination is built on, read at Q0.31
	dsp::Q<30> reach{dsp::Q<30>::one()}; ///< how far the preset reaches: its term is preset · reach
	Format format{Format::Q31};
};

} // namespace deluge::instruments::classic::audio::matrix

namespace deluge::instruments::classic::audio::matrix::detail {

/// The runtime index of the patched param @p id; an id of no patched param is the caller's bug.
[[nodiscard, gnu::always_inline]] constexpr uint8_t patched_index(plugin::ParamId id) {
	const std::optional<params::RuntimeSlot> slot = params::runtime_slot(id);
	if (!slot.has_value() || slot->set != params::RuntimeSet::Patched) {
		std::unreachable();
	}
	return slot->index;
}

/// The fraction bits of a signed Q format.
[[nodiscard]] consteval int fraction_bits(Format format) {
	switch (format) {
	case Format::Q29:
		return 29;
	case Format::Q27:
		return 27;
	case Format::Q24:
		return 24;
	default:
		return 31;
	}
}

/// Every patched param's rules, by its runtime index: set id by id, so the table, not an id's position, decides.
inline constexpr std::array<ParamRules, kNumPatched> kRules = [] {
	using dsp::fixed::ParamCurve;
	using enum ChainKind;
	using enum Format;
	std::array<ParamRules, kNumPatched> table{};
	std::array<bool, kNumPatched> set_once{};
	const auto set = [&](plugin::ParamId id, ChainKind chain, ParamCurve curve, int32_t neutral, int32_t reach,
	                     Format format, CableSum sum = CableSum::AsIs) {
		const uint8_t at = patched_index(id);
		if (set_once[at]) {
			std::unreachable(); // each param once
		}
		set_once[at] = true;
		table[at] = {.chain = chain,
		             .curve = curve,
		             .sum = sum,
		             // Raw: the rows give each neutral and reach as its word
		             .neutral = dsp::Q<31>::from_raw(neutral),
		             .reach = dsp::Q<30>::from_raw(reach),
		             .format = format};
	};
	constexpr int32_t kOne = 1 << 30; // a reach of one
	constexpr int32_t kMax = dsp::fixed::kMaxSampleValue;
	set(params::kOscAVolume, Multiply, ParamCurve::SQUARE, 134217728, kOne, Q31);
	set(params::kOscBVolume, Multiply, ParamCurve::SQUARE, 134217728, kOne, Q31);
	set(params::kVolume, Multiply, ParamCurve::SQUARE, 134217728, kOne, Q31);
	set(params::kNoiseVolume, Multiply, ParamCurve::SQUARE, 134217728, kOne, Q31);
	set(params::kModulator1Volume, Multiply, ParamCurve::SQUARE, 33554432, kOne, Q31);
	set(params::kModulator2Volume, Multiply, ParamCurve::SQUARE, 33554432, kOne, Q31);
	// The square law on purpose: the fold amount's response, and its 4 × neutral headroom
	set(params::kWaveFold, Multiply, ParamCurve::SQUARE, 268435450, kOne, Q31);
	set(params::kModulator1Feedback, Multiply, ParamCurve::LINEAR, 5931642, kOne, Q31);
	set(params::kModulator2Feedback, Multiply, ParamCurve::LINEAR, 5931642, kOne, Q31);
	set(params::kCarrier1Feedback, Multiply, ParamCurve::LINEAR, 5931642, kOne, Q31);
	set(params::kCarrier2Feedback, Multiply, ParamCurve::LINEAR, 5931642, kOne, Q31);
	set(params::kLpfResonance, Multiply, ParamCurve::LINEAR, 268435450, kOne, Q29);
	set(params::kHpfResonance, Multiply, ParamCurve::LINEAR, 268435450, kOne, Q29);
	set(params::kEnv1Sustain, Multiply, ParamCurve::LINEAR, 1073741824, kOne, Q31);
	set(params::kEnv2Sustain, Multiply, ParamCurve::LINEAR, 1073741824, kOne, Q31);
	set(params::kEnv3Sustain, Multiply, ParamCurve::LINEAR, 1073741824, kOne, Q31);
	set(params::kEnv4Sustain, Multiply, ParamCurve::LINEAR, 1073741824, kOne, Q31);
	set(params::kLpfMorph, Multiply, ParamCurve::LINEAR, 268435450, kOne, Q29);
	set(params::kHpfMorph, Multiply, ParamCurve::LINEAR, 268435450, kOne, Q29);
	set(params::kOscAPhaseWidth, Add, ParamCurve::BIPOLAR, 0, kOne, Q31);
	set(params::kOscBPhaseWidth, Add, ParamCurve::BIPOLAR, 0, kOne, Q31);
	set(params::kOscAWavetablePosition, Add, ParamCurve::BIPOLAR, 0, kOne, Q31, CableSum::Doubled);
	set(params::kOscBWavetablePosition, Add, ParamCurve::BIPOLAR, 0, kOne, Q31, CableSum::Doubled);
	set(params::kPan, Add, ParamCurve::BIPOLAR, 0, kOne, Q31);
	set(params::kLpfFrequency, Add, ParamCurve::EXPONENTIAL, 2000000, 751619276, Q31);
	set(params::kPitch, Add, ParamCurve::EXPONENTIAL, kMax, 536870912, Q24);
	set(params::kOscAPitch, Add, ParamCurve::EXPONENTIAL, kMax, 536870912, Q24);
	set(params::kOscBPitch, Add, ParamCurve::EXPONENTIAL, kMax, 536870912, Q24);
	set(params::kModulator1Pitch, Add, ParamCurve::EXPONENTIAL, kMax, 536870912, Q24);
	set(params::kModulator2Pitch, Add, ParamCurve::EXPONENTIAL, kMax, 536870912, Q24);
	set(params::kHpfFrequency, Add, ParamCurve::EXPONENTIAL, 2672947, kOne, Q31);
	set(params::kLfo2Rate, Add, ParamCurve::EXPONENTIAL, 121739, kOne, PhaseIncrement);
	set(params::kLfo4Rate, Add, ParamCurve::EXPONENTIAL, 121739, kOne, PhaseIncrement);
	set(params::kEnv1Attack, Add, ParamCurve::EXPONENTIAL_INVERTED, 4096, 805306368, StageRate);
	set(params::kEnv2Attack, Add, ParamCurve::EXPONENTIAL_INVERTED, 4096, 805306368, StageRate);
	set(params::kEnv3Attack, Add, ParamCurve::EXPONENTIAL_INVERTED, 4096, 805306368, StageRate);
	set(params::kEnv4Attack, Add, ParamCurve::EXPONENTIAL_INVERTED, 4096, 805306368, StageRate);
	set(params::kEnv1Decay, Add, ParamCurve::RELEASE_TABLE, 35840, kOne, StageRate);
	set(params::kEnv2Decay, Add, ParamCurve::RELEASE_TABLE, 35840, kOne, StageRate);
	set(params::kEnv3Decay, Add, ParamCurve::RELEASE_TABLE, 35840, kOne, StageRate);
	set(params::kEnv4Decay, Add, ParamCurve::RELEASE_TABLE, 35840, kOne, StageRate);
	set(params::kEnv1Release, Add, ParamCurve::RELEASE_TABLE, 71680, kOne, StageRate);
	set(params::kEnv2Release, Add, ParamCurve::RELEASE_TABLE, 71680, kOne, StageRate);
	set(params::kEnv3Release, Add, ParamCurve::RELEASE_TABLE, 71680, kOne, StageRate);
	set(params::kEnv4Release, Add, ParamCurve::RELEASE_TABLE, 71680, kOne, StageRate);
	// The DX7's own params patch as oscillator A's volume, pulse width and pitch
	set(params::kDx7Level, Multiply, ParamCurve::SQUARE, 134217728, kOne, Q31);
	set(params::kDx7AmpMod, Add, ParamCurve::BIPOLAR, 0, kOne, Q31);
	set(params::kDx7Pitch, Add, ParamCurve::EXPONENTIAL, kMax, 536870912, Q24);
	set(params::kVolumePostFX, Multiply, ParamCurve::SQUARE, 134217728, kOne, Q27);
	set(params::kVolumePostReverbSend, Multiply, ParamCurve::SQUARE, 134217728, kOne, Q27);
	set(params::kReverbAmount, Multiply, ParamCurve::SQUARE, 134217728, kOne, Q31);
	set(params::kModFXDepth, Multiply, ParamCurve::SQUARE, 526133494, kOne, Q31);
	set(params::kDelayFeedback, Multiply, ParamCurve::LINEAR, 1073741824, kOne, Q31);
	set(params::kDelayRate, Add, ParamCurve::EXPONENTIAL, kMax, 536870912, Q24);
	set(params::kModFXRate, Add, ParamCurve::EXPONENTIAL, 121739, kOne, PhaseIncrement);
	set(params::kLfo1Rate, Add, ParamCurve::EXPONENTIAL, 121739, kOne, PhaseIncrement);
	set(params::kLfo3Rate, Add, ParamCurve::EXPONENTIAL, 121739, kOne, PhaseIncrement);
	set(params::kArpRate, Add, ParamCurve::EXPONENTIAL, kMax, kOne, Q24);
	for (const bool done : set_once) {
		if (!done) {
			std::unreachable(); // every param set
		}
	}
	return table;
}();

/// A non-release param's final value: its curve on its neutral. A function, not a lambda, so a module importer
/// inlines it.
[[nodiscard, gnu::always_inline]] constexpr dsp::Q<31> curve_value(const ParamRules& rules, dsp::Q<29> combination) {
	switch (rules.curve) {
	case dsp::fixed::ParamCurve::SQUARE:
		return dsp::fixed::curve_square(rules.neutral, combination);
	case dsp::fixed::ParamCurve::LINEAR:
		return dsp::fixed::curve_linear(rules.neutral, combination);
	case dsp::fixed::ParamCurve::BIPOLAR:
		return dsp::fixed::curve_bipolar(rules.neutral, combination);
	case dsp::fixed::ParamCurve::EXPONENTIAL_INVERTED:
		// An attack is the exponential of the negated combination; saturating, so the most negative patching is the
		// fastest attack
		return dsp::fixed::curve_exponential(rules.neutral, neg_sat(combination));
	default:
		return dsp::fixed::curve_exponential(rules.neutral, combination);
	}
}

} // namespace deluge::instruments::classic::audio::matrix::detail

export namespace deluge::instruments::classic::audio::matrix {

/// @brief The rules of the patched param @p id.
[[nodiscard, gnu::always_inline]] constexpr const ParamRules& rules_of(plugin::ParamId id) {
	return detail::kRules[detail::patched_index(id)];
}

/// @brief The rules of the patched param the runtime keeps at @p index.
[[nodiscard, gnu::always_inline]] constexpr const ParamRules& rules_at(uint8_t index) {
	return detail::kRules[index];
}

/// @brief The plane the patched param @p id lives in.
[[nodiscard, gnu::always_inline]] constexpr Scope scope_of(plugin::ParamId id) {
	return detail::patched_index(id) < kVoiceParams ? Scope::Voice : Scope::Sound;
}

/// @brief The plane the patched param the runtime keeps at @p index lives in.
[[nodiscard, gnu::always_inline]] constexpr Scope scope_at(uint8_t index) {
	return index < kVoiceParams ? Scope::Voice : Scope::Sound;
}

/// @brief How a cable from @p from shapes its depth into the param at runtime index @p to (an add-chain
/// destination; the other chains take the depth as it is).
[[nodiscard, gnu::always_inline]] constexpr DepthMode depth_mode_at(patch::PatchSource from, uint8_t to) {
	if (to == params::runtime_index(params::kPitch)) {
		return from == patch::PatchSource::Velocity ? DepthMode::SquaredPitchVelocity : DepthMode::SquaredPitchOther;
	}
	for (const plugin::ParamId squared : {params::kOscAPitch, params::kOscBPitch, params::kDx7Pitch,
	                                      params::kModulator1Pitch, params::kModulator2Pitch, params::kDelayRate}) {
		if (to == detail::patched_index(squared)) {
			return DepthMode::Squared;
		}
	}
	return DepthMode::Plain;
}

/// @brief How a cable from @p from shapes its depth into the patched param @p to.
[[nodiscard, gnu::always_inline]] constexpr DepthMode depth_mode_of(patch::PatchSource from, plugin::ParamId to) {
	return depth_mode_at(from, detail::patched_index(to));
}

/// @brief How a cable of @p polarity from @p from, in @p role, reads its source.
[[nodiscard, gnu::always_inline]] constexpr Conversion conversion_of(patch::PatchSource from,
                                                                     patch::CablePolarity polarity, CableRole role) {
	if (from == patch::PatchSource::Aftertouch) {
		if (role == CableRole::Depth) {
			return Conversion::AftertouchDepth;
		}
		return polarity == patch::CablePolarity::Unipolar ? Conversion::AsIs : Conversion::AftertouchBipolar;
	}
	if (from == patch::PatchSource::Y || polarity == patch::CablePolarity::Bipolar) {
		return Conversion::AsIs;
	}
	return Conversion::Unipolar;
}

/// @brief The final word of the patched param the runtime keeps at @p index, from its chain's combination: its curve on
/// its neutral.
/// @param combination Q2.29.
/// @return The final value, as the param's word in its @ref Format.
[[nodiscard, gnu::always_inline]] constexpr int32_t final_word_at(uint8_t index, dsp::Q<29> combination) {
	const ParamRules& rules = rules_at(index);
	if (rules.curve == dsp::fixed::ParamCurve::RELEASE_TABLE) {
		// The neutral times the release rate: the high word, in the neutral's units. Raw: the stage rate's word
		return mul(rules.neutral, dsp::fixed::release_rate(combination)).raw();
	}
	// Raw: the final values are words, each in its param's format (the plane reads them typed)
	return detail::curve_value(rules, combination).raw();
}

/// @brief The patched param @p id's final word from its chain's combination: its curve on its neutral.
/// @param combination Q2.29.
/// @return The final value, as the param's word in its @ref Format.
[[nodiscard, gnu::always_inline]] constexpr int32_t final_word(plugin::ParamId id, dsp::Q<29> combination) {
	return final_word_at(detail::patched_index(id), combination);
}

/// @brief A final word read in format @p F's type: a stage rate as the integer the envelope steps by.
template <Format F>
[[nodiscard, gnu::always_inline]] constexpr auto read_word(int32_t word) {
	// Raw: a final value is its param's word; the format names the type it reads as
	if constexpr (F == Format::StageRate) {
		return word;
	}
	else if constexpr (F == Format::PhaseIncrement) {
		return dsp::UQ<32>::from_raw(static_cast<uint32_t>(word));
	}
	else {
		return dsp::Q<detail::fraction_bits(F)>::from_raw(word);
	}
}

/// @brief The patched param @p Id's neutral, in its format.
template <plugin::ParamId Id>
[[nodiscard, gnu::always_inline]] constexpr auto neutral() {
	// Raw: the neutral's word, read in its param's format
	return read_word<rules_of(Id).format>(rules_of(Id).neutral.raw());
}

} // namespace deluge::instruments::classic::audio::matrix
