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
#pragma once

import std.compat;

/// @file
/// @brief The 257-entry lookup tables more than one layer reads (DSP, the UI's hue wheel and zoom), and their linear
/// readers. A plain header, not a module: DSP headers that hand-built component tests compile include it.

namespace deluge::base {

/// @brief One turn of sine in 256 steps, plus the wrap entry so an interpolating read at step 255 has its neighbour.
/// @details Q15: 32767 is +1.0. Entry i is sin(2πi/256). 16-byte aligned for NEON lane loads.
alignas(16) inline constexpr std::array<int16_t, 257> kSineSmall{
    0,      804,    1608,   2410,   3212,   4011,   4808,   5602,   6393,   7179,   7962,   8739,   9512,   10278,
    11039,  11793,  12539,  13279,  14010,  14732,  15446,  16151,  16846,  17530,  18204,  18868,  19519,  20159,
    20787,  21403,  22005,  22594,  23170,  23731,  24279,  24811,  25329,  25832,  26319,  26790,  27245,  27683,
    28105,  28510,  28898,  29268,  29621,  29956,  30273,  30571,  30852,  31113,  31356,  31580,  31785,  31971,
    32137,  32285,  32412,  32521,  32609,  32678,  32728,  32757,  32767,  32757,  32728,  32678,  32609,  32521,
    32412,  32285,  32137,  31971,  31785,  31580,  31356,  31113,  30852,  30571,  30273,  29956,  29621,  29268,
    28898,  28510,  28105,  27683,  27245,  26790,  26319,  25832,  25329,  24811,  24279,  23731,  23170,  22594,
    22005,  21403,  20787,  20159,  19519,  18868,  18204,  17530,  16846,  16151,  15446,  14732,  14010,  13279,
    12539,  11793,  11039,  10278,  9512,   8739,   7962,   7179,   6393,   5602,   4808,   4011,   3212,   2410,
    1608,   804,    0,      -804,   -1608,  -2410,  -3212,  -4011,  -4808,  -5602,  -6393,  -7179,  -7962,  -8739,
    -9512,  -10278, -11039, -11793, -12539, -13279, -14010, -14732, -15446, -16151, -16846, -17530, -18204, -18868,
    -19519, -20159, -20787, -21403, -22005, -22594, -23170, -23731, -24279, -24811, -25329, -25832, -26319, -26790,
    -27245, -27683, -28105, -28510, -28898, -29268, -29621, -29956, -30273, -30571, -30852, -31113, -31356, -31580,
    -31785, -31971, -32137, -32285, -32412, -32521, -32609, -32678, -32728, -32757, -32767, -32757, -32728, -32678,
    -32609, -32521, -32412, -32285, -32137, -31971, -31785, -31580, -31356, -31113, -30852, -30571, -30273, -29956,
    -29621, -29268, -28898, -28510, -28105, -27683, -27245, -26790, -26319, -25832, -25329, -24811, -24279, -23731,
    -23170, -22594, -22005, -21403, -20787, -20159, -19519, -18868, -18204, -17530, -16846, -16151, -15446, -14732,
    -14010, -13279, -12539, -11793, -11039, -10278, -9512,  -8739,  -7962,  -7179,  -6393,  -5602,  -4808,  -4011,
    -3212,  -2410,  -1608,  -804,   0,
};

/// @brief `32768 * 2^(i/256)` in 256 steps, plus the wrap entry: the zoom transition's "how many times bigger".
inline constexpr std::array<uint16_t, 257> kExpTableSmall{
    32768, 32857, 32946, 33035, 33125, 33215, 33305, 33395, 33486, 33576, 33667, 33759, 33850, 33942, 34034, 34126,
    34219, 34312, 34405, 34498, 34591, 34685, 34779, 34874, 34968, 35063, 35158, 35253, 35349, 35445, 35541, 35637,
    35734, 35831, 35928, 36025, 36123, 36221, 36319, 36417, 36516, 36615, 36715, 36814, 36914, 37014, 37114, 37215,
    37316, 37417, 37518, 37620, 37722, 37824, 37927, 38030, 38133, 38236, 38340, 38444, 38548, 38653, 38757, 38863,
    38968, 39074, 39180, 39286, 39392, 39499, 39606, 39714, 39821, 39929, 40037, 40146, 40255, 40364, 40473, 40583,
    40693, 40804, 40914, 41025, 41136, 41248, 41360, 41472, 41584, 41697, 41810, 41923, 42037, 42151, 42265, 42380,
    42495, 42610, 42726, 42841, 42958, 43074, 43191, 43308, 43425, 43543, 43661, 43780, 43898, 44017, 44137, 44256,
    44376, 44497, 44617, 44738, 44859, 44981, 45103, 45225, 45348, 45471, 45594, 45718, 45842, 45966, 46091, 46216,
    46341, 46467, 46593, 46719, 46846, 46973, 47100, 47228, 47356, 47484, 47613, 47742, 47871, 48001, 48131, 48262,
    48393, 48524, 48655, 48787, 48920, 49052, 49185, 49319, 49452, 49586, 49721, 49856, 49991, 50126, 50262, 50399,
    50535, 50672, 50810, 50947, 51085, 51224, 51363, 51502, 51642, 51782, 51922, 52063, 52204, 52346, 52488, 52630,
    52773, 52916, 53059, 53203, 53347, 53492, 53637, 53782, 53928, 54074, 54221, 54368, 54515, 54663, 54811, 54960,
    55109, 55258, 55408, 55558, 55709, 55860, 56012, 56163, 56316, 56468, 56622, 56775, 56929, 57083, 57238, 57393,
    57549, 57705, 57861, 58018, 58176, 58333, 58491, 58650, 58809, 58968, 59128, 59289, 59449, 59611, 59772, 59934,
    60097, 60260, 60423, 60587, 60751, 60916, 61081, 61247, 61413, 61579, 61746, 61914, 62081, 62250, 62419, 62588,
    62757, 62928, 63098, 63269, 63441, 63613, 63785, 63958, 64132, 64306, 64480, 64655, 64830, 65006, 65182, 65359,
    65535,
};

namespace detail {

/// @brief Where @p input falls in a table: the entry below it, and the bits between that entry and the next as a
///        @p weight_bits-bit weight toward the next.
struct TablePosition {
	int32_t index;
	int32_t weight;
};

[[gnu::always_inline]] constexpr TablePosition table_position(uint32_t input, int32_t num_bits_in_input,
                                                              int32_t num_bits_in_table_size, int32_t weight_bits) {
	const int32_t rshift = num_bits_in_input - weight_bits - num_bits_in_table_size;
	const uint32_t fraction = rshift >= 0 ? input >> rshift : input << -rshift;
	return {.index = static_cast<int32_t>(input >> (num_bits_in_input - num_bits_in_table_size)),
	        .weight = static_cast<int32_t>(fraction & ((1U << weight_bits) - 1))};
}

} // namespace detail

/// @brief Linear interpolation into a signed 2^@p num_bits_in_table_size + 1 entry table, weighted by the low bits of
///        @p input.
/// @param input Position; must not have bits set above @p num_bits_in_input.
/// @param num_bits_in_input Number of significant bits in @p input.
/// @param table The table.
/// @param num_bits_in_table_size Bits of @p input that index @p table.
/// @return The interpolated value, the table's scale times 2^16.
[[gnu::always_inline]] inline int32_t interpolate_table_signed(uint32_t input, int32_t num_bits_in_input,
                                                               const int16_t* table,
                                                               int32_t num_bits_in_table_size = 8) {
	const auto [index, weight] = detail::table_position(input, num_bits_in_input, num_bits_in_table_size, 16);
	return int32_t{table[index]} * (65536 - weight) + int32_t{table[index + 1]} * weight;
}

/// @brief Linear interpolation into an unsigned table -- the unsigned sibling of interpolate_table_signed(), with
///        15-bit weights so kExpTableSmall's largest result (`65535 * 32768`) still fits an int32_t.
/// @param input Position; must not have bits set above @p num_bits_in_input.
/// @param num_bits_in_input Number of significant bits in @p input.
/// @param table The table.
/// @param num_bits_in_table_size Bits of @p input that index @p table.
/// @return The interpolated value, the table's scale times 2^15.
[[gnu::always_inline]] inline int32_t interpolate_table(uint32_t input, int32_t num_bits_in_input,
                                                        const uint16_t* table, int32_t num_bits_in_table_size = 8) {
	const auto [index, weight] = detail::table_position(input, num_bits_in_input, num_bits_in_table_size, 15);
	return int32_t{table[index]} * (32768 - weight) + int32_t{table[index + 1]} * weight;
}

/// @brief Sine of @p phase, read from kSineSmall: the same value as DSP's `kSineTable.value`.
/// @param phase Phase; 2^@p num_bits_in_input is one turn.
/// @param num_bits_in_input Bit width of @p phase.
/// @return The sine, Q31 (the Q15 table blended at Q16).
[[gnu::always_inline]] inline int32_t sine_at(uint32_t phase, uint8_t num_bits_in_input = 32) {
	return interpolate_table_signed(phase, num_bits_in_input, kSineSmall.data(), 8);
}

} // namespace deluge::base
