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
/// @brief The matrix's patching arithmetic, operation for operation: how a cable reads its source and shapes its
/// depth, how a chain combines its terms, and the four-lane forms the uncabled params take.
///
/// Formats: a source value is Q0.31 (bipolar, or unipolar as a cable reads it); a cable's depth Q1.30, [−1, 1]; a
/// chain's running total, a term and a combination Q2.29 (2^29 is one); a preset Q0.31, the stored knob word; a
/// reach Q1.30, positive. Each scalar function is the reference its four-lane form is proven against.
export module deluge.instruments.classic.audio.matrix:arithmetic;

import std.compat;
import deluge.dsp.core;
import deluge.dsp.vector;
import deluge.dsp.fixed.curves;
import :rules;

export namespace deluge::instruments::classic::audio::matrix {

/// @brief One, in the chains' Q2.29 and the depth results' scale.
inline constexpr dsp::Q<29> kOne = dsp::Q<29>::one();

/// @brief A source value as a cable reads it.
[[nodiscard, gnu::always_inline]] constexpr dsp::Q<31> convert(Conversion conversion, dsp::Q<31> value) {
	constexpr dsp::Q<31> kHalf = halve_floor(dsp::Q<31>::max());
	switch (conversion) {
	case Conversion::AsIs:
		return value;
	case Conversion::Unipolar: // half the bipolar value, rounded toward zero, centred one LSB under a half
		return add_wrap(halve_toward_zero(value), kHalf);
	case Conversion::AftertouchBipolar: // the unipolar value centred and doubled, wrapping
		return scale_shl_wrap<1>(sub_wrap(value, kHalf));
	case Conversion::AftertouchDepth: // the same about the true half
		return scale_shl_wrap<1>(sub_wrap(value, dsp::q<31>(0.5)));
	}
	std::unreachable();
}

/// @brief A cable's depth, shaped by @p mode.
[[nodiscard, gnu::always_inline]] constexpr dsp::Q<30> shape_depth(DepthMode mode, dsp::Q<30> depth) {
	if (mode == DepthMode::Plain) {
		return depth;
	}
	// The depth squared to Q29, its sign kept: raw, an integer product of the two truncated factors
	int32_t output = (depth.raw() >> 15) * (depth.raw() >> 16);
	if (depth < dsp::Q<30>{}) {
		output = -output;
	}
	auto squared = dsp::Q<29>::from_raw(output);
	if (mode == DepthMode::SquaredPitchVelocity) { // times 2/3: velocity's steps are semitones
		squared = mul_r_as_wrap<dsp::Q<29>>(squared, dsp::q<31>(2.0 / 3.0));
	}
	else if (mode == DepthMode::SquaredPitchOther) { // times 1/√2: three octaves
		squared = mul_r_as_wrap<dsp::Q<29>>(squared, dsp::q<31>(1.0 / std::numbers::sqrt2));
	}
	// Raw: the square's word is the shaped depth: a full depth's square is 2^29, half the plain one's reach
	return dsp::reinterpret_bits<dsp::Q<30>>(squared);
}

/// @brief A cable's term: its source scaled by its depth, then by the depth result @p range scaling it (one when
/// none does), held to [−1, 1): the product is Q26, clamped to its 27 bits and moved back to Q29.
[[nodiscard, gnu::always_inline]] constexpr dsp::Q<29> cable_term(dsp::Q<31> source, dsp::Q<30> depth,
                                                                  dsp::Q<29> range) {
	return as_wrap<dsp::Q<29>>(clamp_bits<27>(mul(mul(source, depth), range)));
}

/// @brief A depth cable's term: its source scaled by its depth, with no range step.
[[nodiscard, gnu::always_inline]] constexpr dsp::Q<29> depth_term(dsp::Q<31> source, dsp::Q<30> depth) {
	return mul(source, depth);
}

/// @brief One step of a multiply chain: the running total times (1 + @p term), Q26, held to [−4, 4) and back at
/// Q29. A term lies in [−2^29, 2^29] (a cable's is held to one, a preset's is at most half its reach), so 1 + term
/// lies in [0, 2^30] and cannot wrap.
[[nodiscard, gnu::always_inline]] constexpr dsp::Q<29> multiply_step(dsp::Q<29> total, dsp::Q<29> term) {
	return as_wrap<dsp::Q<29>>(clamp_bits<29>(mul(total, add_wrap(term, kOne))));
}

/// @brief One step of an add chain: a saturating sum.
[[nodiscard, gnu::always_inline]] constexpr dsp::Q<29> add_step(dsp::Q<29> total, dsp::Q<29> term) {
	return add_sat(total, term);
}

/// @brief A preset's term: the preset times the param's reach.
[[nodiscard, gnu::always_inline]] constexpr dsp::Q<29> preset_term(dsp::Q<31> preset, dsp::Q<30> reach) {
	return mul(preset, reach);
}

/// @brief An add chain's cable sum doubled (@ref CableSum::Doubled), held to the 31-bit range first, so the top is
/// 2^31 − 2.
[[nodiscard, gnu::always_inline]] constexpr dsp::Q<29> double_sum(dsp::Q<29> total) {
	return scale_shl_wrap<1>(clamp_bits<31>(total));
}

/// @brief A depth destination's result from its chain's combination.
[[nodiscard, gnu::always_inline]] constexpr dsp::Q<29> depth_result(dsp::Q<29> combination) {
	return dsp::fixed::curve_linear(kOne, combination);
}

/// @brief An uncabled param's combination: a multiply chain's single step from its preset's term, an add chain's
/// term.
[[nodiscard, gnu::always_inline]] constexpr dsp::Q<29> uncabled_combination(ChainKind chain, dsp::Q<29> term) {
	return chain == ChainKind::Multiply ? sub_wrap(multiply_step(kOne, term), kOne) : add_step(dsp::Q<29>{}, term);
}

/// @brief Four params' preset terms, from their presets and their reaches: @ref preset_term lane for lane (a reach
/// is positive, so never the operand the doubling multiply saturates).
[[nodiscard, gnu::always_inline]] constexpr dsp::QVec<29> preset_terms(dsp::QVec<31> presets, dsp::QVec<30> reaches) {
	return as_floor<dsp::QVec<29>>(mul_doubling_sat(reaches, presets));
}

/// @brief Four uncabled multiply-chain params' combinations from their preset terms: the scalar step's
/// multiply_step(kOne, term) − kOne lane for lane. The step drops the term's low three bits and cannot saturate, as
/// a term lies in [−2^30, 2^30].
[[nodiscard, gnu::always_inline]] constexpr dsp::QVec<29> uncabled_multiply(dsp::QVec<29> terms) {
	return scale_shl_wrap<3>(scale_shr_floor<3>(terms));
}

} // namespace deluge::instruments::classic::audio::matrix
