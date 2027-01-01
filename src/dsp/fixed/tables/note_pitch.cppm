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
/// @brief The note pitch tables: the top octave's wave increments and the ratios of the semitones within an octave.
export module deluge.dsp.fixed.tables:note_pitch;

import std.compat;
import deluge.dsp.core;

namespace deluge::dsp::fixed::tables::detail {

/// @brief A wave's phase increment for each semitone of the octave from E10 to D#11: UQ0.32 words of a cycle per
/// sample at 44.1 kHz.
/// @details Lower octaves shift these right. Each stays under 2^31 with the most cents a part adds (125).
inline constexpr std::array<uint32_t, 12> kTopOctaveIncrements{1027294024, 1088380105, 1153098554, 1221665363,
                                                               1294309365, 1371273005, 1452813141, 1539201906,
                                                               1630727614, 1727695724, 1830429858, 1939272882};

/// @brief 2^(n/12) for n from 0 to 11 semitones: Q1.30 words (2^30 is a ratio of 1.0).
inline constexpr std::array<int32_t, 12> kSemitoneRatios{1073741824, 1137589835, 1205234447, 1276901417,
                                                         1352829926, 1433273380, 1518500250, 1608794974,
                                                         1704458901, 1805811301, 1913190429, 2026954652};

} // namespace deluge::dsp::fixed::tables::detail

export namespace deluge::dsp::fixed::tables {

/// @brief The wave increment of @p semitone (0 to 11) in the top octave, from E10.
[[nodiscard]] constexpr UQ<32> top_octave_increment(int32_t semitone) {
	// Crossing: a stored table word.
	return UQ<32>::from_raw(detail::kTopOctaveIncrements[semitone]);
}

/// @brief 2^(@p semitone / 12), for @p semitone from 0 to 11.
[[nodiscard]] constexpr Q<30> semitone_ratio(int32_t semitone) {
	// Crossing: a stored table word.
	return Q<30>::from_raw(detail::kSemitoneRatios[semitone]);
}

} // namespace deluge::dsp::fixed::tables
