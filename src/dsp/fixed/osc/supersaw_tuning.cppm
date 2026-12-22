/*
 * Copyright © 2026 Mark Adams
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
/// @brief The supersaw's tuning, shared by the fixed Supersaw and the float warp engine's SUPER.
export module deluge.dsp.fixed.osc:supersaw_tuning;

import std.compat;

export namespace deluge::dsp::supersaw {

/// @brief Each copy's frequency offset at full detune, from Adam Szabo's measurements of a JP-8000 ("How to Emulate
/// the Super Saw", 2010), and a spare lane so the increments can be worked out as two vectors.
/// @details Ordered as copies get added: the centre, then the outer pair, so that a few copies still spread as wide as
/// seven, then the middle pair, then the inner pair.
alignas(16) inline constexpr std::array<float, 8> kDetuneOffsets = {
    0.f, -0.11002313f, 0.10745242f, -0.06288439f, 0.06216538f, -0.01952356f, 0.01991221f, 0.f,
};

/// @brief The spread at the top of its range; detune is the spread squared.
inline constexpr float kMaxSpread = 0.6f;

/// @brief The centre copy's level at @p spread before normalising (Szabo's curve): it fades as the spread goes up.
/// T is float, or a pack of floats whose lanes are spreads.
template <class T>
constexpr T centre_mix(T spread) {
	return T{0.99785f} - T{0.55366f} * spread;
}
/// @brief Each side copy's level at @p spread before normalising (Szabo's curve): it comes up as the spread does.
template <class T>
constexpr T side_mix(T spread) {
	return (T{1.2841f} - T{0.73764f} * spread) * spread + T{0.044372f};
}

/// @brief A golden ratio of a cycle, as a u32 phase: the step between side copies' starting phases.
inline constexpr uint32_t kSideStep = 0x9E3779B9u;

/// @brief Side copy @p i's (0-based) starting phase for a centre at @p centre: a retriggered note always starts the
/// same way, and no two copies start in phase.
constexpr uint32_t side_phase(uint32_t centre, std::size_t i) {
	return centre + (static_cast<uint32_t>(i + 1) * kSideStep);
}

} // namespace deluge::dsp::supersaw
