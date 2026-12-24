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
/// @brief Stateless q31 sine-table evaluator — the leaf oscillator math kernel.
export module deluge.dsp.fixed.osc:sine;

import std.compat;
import argon;
import deluge.dsp.core;
import deluge.dsp.vector;

export namespace deluge::dsp::fixed {} // namespace deluge::dsp::fixed

namespace deluge::dsp::fixed::detail {
/// Interleaved {value, diff} sine table; sine(x) ≈ value + diff * fraction.
inline constexpr std::array<int16_t, 512> kSineWaveDiff = {
    0,      804,  804,    804,  1608,   802,  2410,   802,  3212,   799,  4011,   797,  4808,   794,  5602,   791,
    6393,   786,  7179,   783,  7962,   777,  8739,   773,  9512,   766,  10278,  761,  11039,  754,  11793,  746,
    12539,  740,  13279,  731,  14010,  722,  14732,  714,  15446,  705,  16151,  695,  16846,  684,  17530,  674,
    18204,  664,  18868,  651,  19519,  640,  20159,  628,  20787,  616,  21403,  602,  22005,  589,  22594,  576,
    23170,  561,  23731,  548,  24279,  532,  24811,  518,  25329,  503,  25832,  487,  26319,  471,  26790,  455,
    27245,  438,  27683,  422,  28105,  405,  28510,  388,  28898,  370,  29268,  353,  29621,  335,  29956,  317,
    30273,  298,  30571,  281,  30852,  261,  31113,  243,  31356,  224,  31580,  205,  31785,  186,  31971,  166,
    32137,  148,  32285,  127,  32412,  109,  32521,  88,   32609,  69,   32678,  50,   32728,  29,   32757,  10,
    32767,  -10,  32757,  -29,  32728,  -50,  32678,  -69,  32609,  -88,  32521,  -109, 32412,  -127, 32285,  -148,
    32137,  -166, 31971,  -186, 31785,  -205, 31580,  -224, 31356,  -243, 31113,  -261, 30852,  -281, 30571,  -298,
    30273,  -317, 29956,  -335, 29621,  -353, 29268,  -370, 28898,  -388, 28510,  -405, 28105,  -422, 27683,  -438,
    27245,  -455, 26790,  -471, 26319,  -487, 25832,  -503, 25329,  -518, 24811,  -532, 24279,  -548, 23731,  -561,
    23170,  -576, 22594,  -589, 22005,  -602, 21403,  -616, 20787,  -628, 20159,  -640, 19519,  -651, 18868,  -664,
    18204,  -674, 17530,  -684, 16846,  -695, 16151,  -705, 15446,  -714, 14732,  -722, 14010,  -731, 13279,  -740,
    12539,  -746, 11793,  -754, 11039,  -761, 10278,  -766, 9512,   -773, 8739,   -777, 7962,   -783, 7179,   -786,
    6393,   -791, 5602,   -794, 4808,   -797, 4011,   -799, 3212,   -802, 2410,   -802, 1608,   -804, 804,    -804,
    0,      -804, -804,   -804, -1608,  -802, -2410,  -802, -3212,  -799, -4011,  -797, -4808,  -794, -5602,  -791,
    -6393,  -786, -7179,  -783, -7962,  -777, -8739,  -773, -9512,  -766, -10278, -761, -11039, -754, -11793, -746,
    -12539, -740, -13279, -731, -14010, -722, -14732, -714, -15446, -705, -16151, -695, -16846, -684, -17530, -674,
    -18204, -664, -18868, -651, -19519, -640, -20159, -628, -20787, -616, -21403, -602, -22005, -589, -22594, -576,
    -23170, -561, -23731, -548, -24279, -532, -24811, -518, -25329, -503, -25832, -487, -26319, -471, -26790, -455,
    -27245, -438, -27683, -422, -28105, -405, -28510, -388, -28898, -370, -29268, -353, -29621, -335, -29956, -317,
    -30273, -298, -30571, -281, -30852, -261, -31113, -243, -31356, -224, -31580, -205, -31785, -186, -31971, -166,
    -32137, -148, -32285, -127, -32412, -109, -32521, -88,  -32609, -69,  -32678, -50,  -32728, -29,  -32757, -10,
    -32767, 10,   -32757, 29,   -32728, 50,   -32678, 69,   -32609, 88,   -32521, 109,  -32412, 127,  -32285, 148,
    -32137, 166,  -31971, 186,  -31785, 205,  -31580, 224,  -31356, 243,  -31113, 261,  -30852, 281,  -30571, 298,
    -30273, 317,  -29956, 335,  -29621, 353,  -29268, 370,  -28898, 388,  -28510, 405,  -28105, 422,  -27683, 438,
    -27245, 455,  -26790, 471,  -26319, 487,  -25832, 503,  -25329, 518,  -24811, 532,  -24279, 548,  -23731, 561,
    -23170, 576,  -22594, 589,  -22005, 602,  -21403, 616,  -20787, 628,  -20159, 640,  -19519, 651,  -18868, 664,
    -18204, 674,  -17530, 684,  -16846, 695,  -16151, 705,  -15446, 714,  -14732, 722,  -14010, 731,  -13279, 740,
    -12539, 746,  -11793, 754,  -11039, 761,  -10278, 766,  -9512,  773,  -8739,  777,  -7962,  783,  -7179,  786,
    -6393,  791,  -5602,  794,  -4808,  797,  -4011,  799,  -3212,  802,  -2410,  802,  -1608,  804,  -804,   804,
};

/// @brief The table's entries as words: {value, diff} in the low and high halves.
consteval std::array<uint32_t, 256> entries_of(const std::array<int16_t, 512>& pairs) {
	std::array<uint32_t, 256> words{};
	for (size_t i = 0; i < words.size(); i++) {
		words[i] = static_cast<uint16_t>(pairs[2 * i]) | (uint32_t{static_cast<uint16_t>(pairs[(2 * i) + 1])} << 16);
	}
	return words;
}

/// @brief The sine table's 256 entries, each its {value, diff} pair of Q15 words as one word: the value in the low
/// half, the difference to the next entry in the high half. One aligned load reads an entry; cache-line aligned
/// (placement only, so golden-neutral).
alignas(32) inline constexpr std::array<uint32_t, 256> kSineEntries = entries_of(kSineWaveDiff);
} // namespace deluge::dsp::fixed::detail

export namespace deluge::dsp::fixed {

/// @brief Evaluate the sine table at four phases at once, with linear interpolation.
///
/// This is a pure function of @p phase, **not** an oscillator: it owns no phase or
/// frequency. Phase generation — advancing by an increment, unison spread, hard sync —
/// belongs to the caller (today @c Voice, later the source engine), not here.
///
/// Frequency modulation needs no separate entry point: FM is simply evaluating the
/// sine at a modulated phase, so the caller adds the modulation to @p phase, e.g.
/// @code sine(phase + (modulation << 8)) @endcode
///
/// @param phase Four phase positions, each a full-circle q32 value (2^32 == one cycle).
/// @return Four interpolated sine samples, Q31: each Q15 entry widened to Q31 plus the doubled, saturating product
///         of the Q15 difference and the Q15 weight. The caller applies amplitude.
[[nodiscard]] Argon<int32_t> sine(Argon<uint32_t> phase);

/// @brief The table entries of four phases, looked up on the core.
///
/// The NEON gather in sine() has to move each lane's index back to the core to form its address, and on the
/// Cortex-A9 each NEON-to-core move waits for the NEON pipeline to drain. Here the caller hands the phases as core
/// words, each entry is one aligned load, and the four words cross to NEON in two `vmov d, r, r` (core to NEON, the
/// direction that does not stall).
///
/// @param p0,p1,p2,p3 The four phases, full-circle q32 words; the same phases as the lanes later passed to sine().
/// @return The four entries, lane i the entry of @p p<i>.
[[gnu::always_inline, nodiscard]] inline Argon<uint32_t> sine_entries(uint32_t p0, uint32_t p1, uint32_t p2,
                                                                      uint32_t p3) {
	const auto& table = detail::kSineEntries;
	const uint64_t low = table[p0 >> 24] | (uint64_t{table[p1 >> 24]} << 32);
	const uint64_t high = table[p2 >> 24] | (uint64_t{table[p3 >> 24]} << 32);
	return Argon<uint32_t>{ArgonHalf<uint32_t>::Create(low), ArgonHalf<uint32_t>::Create(high)};
}

/// @brief sine() of four phases whose entries the caller looked up on the core (@ref sine_entries): bit-identical to
/// sine(@p phase), with no NEON-to-core move.
/// @param phase The four phases, full-circle q32 values.
/// @param entries sine_entries() of the same four phases.
[[gnu::always_inline, nodiscard]] inline Argon<int32_t> sine(Argon<uint32_t> phase, Argon<uint32_t> entries) {
	// The Q15 weight, as sine() takes it: the 15 phase bits below the index
	ArgonHalf<int16_t> fraction = phase.ShiftRightNarrow<9>().BitwiseAnd(0x7FFF).As<int16_t>();
	// The entries' halves apart: the values are the even halfwords, the differences the odd (one `vuzp`)
	const auto [values, diffs] = entries.GetLow().As<int16_t>().UnzipWith(entries.GetHigh().As<int16_t>());
	const auto value = Q16Half<15>::from_raw(values);
	const auto diff = Q16Half<15>::from_raw(diffs);
	return mla_doubling_wide_sat(from_q16(value), diff, Q16Half<15>::from_raw(fraction)).raw();
}

/// @brief One sample of an FM operator's sine, in the operator's 24-bit phase format.
///
/// The scalar step for the serial FM **feedback** path, which has a sample-to-sample
/// data dependency and so cannot vectorise. It is deliberately not the scalar
/// counterpart of sine(): it evaluates in a 24-bit phase (the carrier shifted down by
/// 8) and omits the interpolation doubling, so its output is bit-distinct. This is an
/// FM-operator concern that merely shares the sine table; it will move to the FM engine
/// in Phase 3.
///
/// @param carrier_phase The operator's carrier phase.
/// @param phase_shift The phase modulation to add, its word in 24-bit phase units.
/// @return The interpolated sine sample: the Q15 entry at Q31 plus the Q15 difference times the Q16 weight (Q15 × Q16
/// is Q31, so no doubling). An integer lerp, kept integer.
[[gnu::always_inline, nodiscard]] inline Q<31> sine_fm_operator(UQ<32> carrier_phase, uint32_t phase_shift) {
	// The operator works in a 24-bit phase: drop the carrier's low 8 bits and add the (already 24-bit) modulation.
	const uint32_t phase = (carrier_phase.raw() >> 8) + phase_shift;
	// Interpolation weight: the low 16 bits of the 24-bit phase, a Q16 fraction.
	const auto fraction = static_cast<int32_t>(phase & 0xFFFF);
	// The entry: the top 8 bits of the 24-bit phase
	const uint32_t pair = detail::kSineEntries[(phase >> 16) & 0xFF];
	const auto value = static_cast<int32_t>(pair << 16);   // the value promoted to the Q31 high half
	const int32_t diff = static_cast<int32_t>(pair) >> 16; // the sign-extended difference
	return Q<31>::from_raw(value + (diff * fraction));
}

} // namespace deluge::dsp::fixed
