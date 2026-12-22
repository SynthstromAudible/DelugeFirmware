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

export module deluge.dsp.fixed.filter:filter_modes;

import std.compat;
import deluge.base.numeric.int_limits;
import deluge.dsp.core;
import deluge.dsp.fixed.curves;

export namespace deluge::dsp::fixed {

/// @brief The ladder low-pass's modes.
enum class LowPassLadderMode : uint8_t {
	TRANSISTOR_12DB,       ///< The half ladder: two low-pass sections and an all-pass.
	TRANSISTOR_24DB,       ///< The full ladder: four low-pass sections.
	TRANSISTOR_24DB_DRIVE, ///< The full ladder with saturated feedback, oversampled at high resonance.
};

/// @brief The state-variable filter's modes as a low-pass slot uses them, and as a high-pass slot does.
enum class SvfMode : uint8_t {
	BAND,  ///< The morph sweeps low → band → high.
	NOTCH, ///< The morph sweeps low → high, through the notch their sum makes.
};

/// @brief Which filters a set runs and how they are joined.
enum class FilterRoute : uint8_t {
	HIGH_TO_LOW, ///< The high-pass, then the low-pass.
	LOW_TO_HIGH, ///< The low-pass, then the high-pass.
	PARALLEL,    ///< Each on its own copy of the input, the two outputs summed (wrapping on overflow).
};

/// @brief What a set's low-pass slot runs: a ladder mode, an SVF mode, or nothing.
struct LowPassSlot {
	/// @brief The slot's filter family, or OFF.
	enum class Kind : uint8_t { OFF, LADDER, SVF };
	Kind kind{Kind::OFF};
	/// The ladder's mode, read when @ref kind is LADDER.
	LowPassLadderMode ladder{};
	/// The SVF's mode, read when @ref kind is SVF.
	SvfMode svf{};

	bool operator==(const LowPassSlot&) const = default;
};

/// @brief What a set's high-pass slot runs: the ladder, an SVF mode, or nothing.
struct HighPassSlot {
	/// @brief The slot's filter family, or OFF.
	enum class Kind : uint8_t { OFF, LADDER, SVF };
	Kind kind{Kind::OFF};
	/// The SVF's mode, read when @ref kind is SVF.
	SvfMode svf{};

	bool operator==(const HighPassSlot&) const = default;
};

/// @brief One block's settings of a filter (each as the param's final value).
struct FilterConfig {
	/// The cutoff: lifted by 2^5 (saturating) onto @ref instant_tan's angle, so 2^26 and above reach the top of its
	/// table.
	Q<31> frequency;
	/// The resonance, 0 to just under one (536870911: four times it is the full Q31 range).
	Q<29> resonance;
	/// The morph: each filter lifts it to Q31 (by 2^2, saturating) before use.
	Q<29> morph;
	/// Whether the drive ladder may oversample: false under CPU load. Filters that never oversample have no use for it.
	bool allow_oversampling;

	bool operator==(const FilterConfig&) const = default;
};

/// @brief A cutoff warped onto the filters' frequency scale, with the reciprocals the filters build on.
struct CurvedFrequency {
	/// tan(f), Q28.
	Q<28> tanned;
	/// 1 / (1 + tan(f)), Q31: the reciprocal of 1 + tan(f) at Q27.
	Q<31> divide_by_one_plus_tanned;
	/// The moveability tan(f) / (1 + tan(f)), Q31.
	Q<31> fc;
};

/// @brief Warps @p frequency (Q31, see @ref FilterConfig::frequency) through tan, and derives 1 / (1 + tan) and the
/// moveability from it.
[[nodiscard]] inline CurvedFrequency curve_frequency(Q<31> frequency) {
	/// One at Q58: divided by a Q27 value, it gives the reciprocal at Q31.
	constexpr double kOneQ58 = 288230376151711744.0;
	const Q<28> tanned = instant_tan(scale_shl_clamp_then_shift<5>(frequency));
	const Q<27> one_plus_tanned = add_wrap(Q<27>::one(), as_floor<Q<27>>(tanned));
	// Raw: a double reciprocal. At cutoff 0 it is 2^31, one past q31's top, so it saturates to one at Q31 first, as the
	// A9's VCVT would: the cast of 2^31 itself is undefined.
	const auto divide_by_one_plus_tanned = Q<31>::from_raw(static_cast<int32_t>(
	    std::min(kOneQ58 / static_cast<double>(one_plus_tanned.raw()), double{base::numeric::kMaxOf<int32_t>})));
	return {
	    .tanned = tanned,
	    .divide_by_one_plus_tanned = divide_by_one_plus_tanned,
	    .fc = mul_r_as_wrap<Q<31>>(tanned, divide_by_one_plus_tanned),
	};
}

} // namespace deluge::dsp::fixed
