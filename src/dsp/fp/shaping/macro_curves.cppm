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
/// @brief MI's waveshaper and wavefolder curves, regenerated from their formulas once, off the audio tier.
export module deluge.dsp.fp.shaping:macro_curves;

import std.compat;
import deluge.base.contract;
import deluge.dsp.core;

export namespace deluge::dsp::fp {

/// @brief Points in one waveshaper curve: input −1 … 1 in 256 steps.
inline constexpr std::size_t kWsCurveSize = 257;
/// @brief The waveshaper curves: inverse tan, inverse sin, linear, bump, double bump.
inline constexpr std::size_t kWsCurves = 5;
/// @brief Points in one wavefolder curve, guard points included: index 1 … 513 spans the input, as MI's `lut + 1`.
inline constexpr std::size_t kFoldCurveSize = 516;
/// @brief The wavefolder curves: MI's lut_fold and lut_fold_2.
inline constexpr std::size_t kFoldCurves = 2;

} // namespace deluge::dsp::fp

namespace deluge::dsp::fp::detail {
// NOLINTBEGIN(cppcoreguidelines-avoid-non-const-global-variables,bugprone-dynamic-static-initializers): written once,
// by build_macro_curves().
/// The waveshaper curves, one after another (all-zero until build_macro_curves() writes them).
extern std::array<f32, kWsCurves * kWsCurveSize> ws_curve_storage;
/// The wavefolder curves, one after another.
extern std::array<f32, kFoldCurves * kFoldCurveSize> fold_curve_storage;
/// Whether build_macro_curves() has filled the storage.
extern bool macro_curves_built;
// NOLINTEND(cppcoreguidelines-avoid-non-const-global-variables,bugprone-dynamic-static-initializers)
} // namespace deluge::dsp::fp::detail

export namespace deluge::dsp::fp {

/// @brief Fills the curves. Call once before the first @ref ws_curve or @ref fold_curve, off the audio tier; a second
/// call does nothing.
/// @details Heavily based on Mutable Instruments' code, copyright 2016 Emilie Gillet (MIT License): the formulas of
/// resources/lookup_tables.py, evaluated in double with no library function but the correctly rounded square
/// root (series for the sines, cosines, arctangent and tangent, and exp_negative), and stored as f32. The
/// waveshaper curves are the odd extension of each formula over 129 points, scaled by 32767/32768 as MI's int16
/// tables read, unrounded.
void build_macro_curves();

/// @brief The waveshaper curves, @ref kWsCurves of @ref kWsCurveSize points one after another, for a gather.
/// @pre build_macro_curves() has run.
[[nodiscard]] inline const f32* ws_curves() {
	deluge::contract::audit(detail::macro_curves_built);
	return detail::ws_curve_storage.data();
}

/// @brief Waveshaper curve @p i (0 … 4: inverse tan, inverse sin, linear, bump, double bump).
/// @pre build_macro_curves() has run.
[[nodiscard]] inline std::span<const f32, kWsCurveSize> ws_curve(std::size_t i) {
	deluge::contract::audit(i < kWsCurves);
	return std::span<const f32, kWsCurveSize>{ws_curves() + (i * kWsCurveSize), kWsCurveSize};
}

/// @brief The wavefolder curves, @ref kFoldCurves of @ref kFoldCurveSize points one after another, for a gather.
/// @pre build_macro_curves() has run.
[[nodiscard]] inline const f32* fold_curves() {
	deluge::contract::audit(detail::macro_curves_built);
	return detail::fold_curve_storage.data();
}

/// @brief Wavefolder curve @p i (0: lut_fold, 1: lut_fold_2).
/// @pre build_macro_curves() has run.
[[nodiscard]] inline std::span<const f32, kFoldCurveSize> fold_curve(std::size_t i) {
	deluge::contract::audit(i < kFoldCurves);
	return std::span<const f32, kFoldCurveSize>{fold_curves() + (i * kFoldCurveSize), kFoldCurveSize};
}

} // namespace deluge::dsp::fp
