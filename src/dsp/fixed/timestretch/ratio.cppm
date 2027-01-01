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

export module deluge.dsp.fixed.timestretch:ratio;

import std.compat;
import deluge.dsp.core;
import deluge.dsp.fixed.sample_read;
import :hop_tuning;

/// @file
/// @brief The stretch ratios a sample's playback derives from its pitch, its manual stretch and a sequence sync. Each
/// is a 64-bit quotient or product of the words, saturated at 2^32 - 1 rather than wrapped where it passes 32 bits: a
/// wrapped ratio falls toward 0 and stalls the sample (decision 3 of docs/dev/time_stretcher_design.md).

namespace deluge::dsp::fixed::timestretch::detail {
/// @brief @p value, or 2^32 - 1 where it passes 32 bits.
[[nodiscard]] constexpr uint32_t saturate(uint64_t value) noexcept {
	return value > std::numeric_limits<uint32_t>::max() ? std::numeric_limits<uint32_t>::max()
	                                                    : static_cast<uint32_t>(value);
}
} // namespace deluge::dsp::fixed::timestretch::detail

// The module's own short name for the increment it reads, not exported
namespace deluge::dsp::fixed::timestretch {
using sample_read::Increment;
} // namespace deluge::dsp::fixed::timestretch

export namespace deluge::dsp::fixed::timestretch {

/// @brief The ratio that undoes @p increment against @p neutral, so the sample's speed holds while its pitch moves:
/// their quotient, saturated (about 8 octaves below the root it would pass 32 bits).
/// @param neutral The increment that plays the sample at its natural pitch, UQ8.24.
/// @param increment The increment it plays at, UQ8.24; not 0.
/// @return The ratio, UQ8.24.
[[nodiscard]] constexpr Ratio ratio_undoing_pitch(Increment neutral, Increment increment) noexcept {
	// Raw: base's fixed point has no 64-bit quotient of UQ words, and the playback's integer quotient is the contract
	return Ratio::from_raw(detail::saturate((uint64_t{neutral.raw()} << 24) / increment.raw()));
}

/// @brief The furthest a manual time-stretch amount reaches either way, in semitones: the amounts the factors cover.
inline constexpr int32_t kManualStretchLimit = 48;

/// @brief The factors a manual time-stretch amount scales a ratio by, 2^(amount / 12) in UQ8.24 for the amounts
/// -kManualStretchLimit to +kManualStretchLimit, indexed by the amount + kManualStretchLimit.
inline constexpr std::array<Ratio, (2 * kManualStretchLimit) + 1> kManualStretch = [] {
	// Raw: the factors as recorded, UQ8.24 words
	constexpr std::array<uint32_t, (2 * kManualStretchLimit) + 1> kWords{
	    1048576u,   1110928u,   1176987u,   1246974u,   1321123u,   1399681u,   1482910u,   1571089u,   1664511u,
	    1763488u,   1868350u,   1979448u,   2097152u,   2221855u,   2353974u,   2493948u,   2642246u,   2799362u,
	    2965821u,   3142178u,   3329021u,   3526975u,   3736700u,   3958896u,   4194304u,   4443710u,   4707947u,
	    4987896u,   5284492u,   5598724u,   5931642u,   6284355u,   6658043u,   7053950u,   7473400u,   7917792u,
	    8388608u,   8887421u,   9415894u,   9975792u,   10568984u,  11197448u,  11863283u,  12568711u,  13316085u,
	    14107901u,  14946800u,  15835583u,  16777216u,  17774841u,  18831788u,  19951585u,  21137968u,  22394897u,
	    23726566u,  25137421u,  26632170u,  28215802u,  29893600u,  31671166u,  33554432u,  35549682u,  37663576u,
	    39903169u,  42275935u,  44789793u,  47453133u,  50274843u,  53264341u,  56431603u,  59787201u,  63342333u,
	    67108864u,  71099365u,  75327153u,  79806339u,  84551870u,  89579586u,  94906266u,  100549686u, 106528681u,
	    112863206u, 119574402u, 126684666u, 134217728u, 142198729u, 150654306u, 159612677u, 169103741u, 179159172u,
	    189812531u, 201099372u, 213057363u, 225726413u, 239148804u, 253369332u, 268435456u,
	};
	std::array<Ratio, (2 * kManualStretchLimit) + 1> factors{};
	std::ranges::transform(kWords, factors.begin(), [](uint32_t word) { return Ratio::from_raw(word); });
	return factors;
}();
// A factor of 0 stops the sample, and a loop's length check then divides by it: every amount in range has a factor
static_assert(std::ranges::none_of(kManualStretch, [](Ratio factor) { return factor == Ratio{}; }));

/// @brief @p ratio scaled by the manual time-stretch @p amount, saturated.
/// @param ratio The ratio, UQ8.24.
/// @param amount Semitones of stretch; held to ±kManualStretchLimit, the amounts the factors cover.
/// @return The scaled ratio, UQ8.24.
[[nodiscard]] constexpr Ratio manual_stretch(Ratio ratio, int32_t amount) noexcept {
	const int32_t within = std::clamp(amount, -kManualStretchLimit, kManualStretchLimit);
	const Ratio factor = kManualStretch[static_cast<size_t>(within + kManualStretchLimit)];
	// Raw: base's fixed point has no 64-bit product of UQ words, and the playback's integer product is the contract
	return Ratio::from_raw(detail::saturate((uint64_t{ratio.raw()} * factor.raw()) >> 24));
}

/// @brief The ratio that fits a sample into a synced note, saturated.
/// @param sample_frames The sample's length at the system rate, frames.
/// @param note_frames The note's length, frames; not 0.
/// @return 2^24 * sample / note: the ratio, UQ8.24.
[[nodiscard]] constexpr Ratio sync_stretch(uint32_t sample_frames, uint32_t note_frames) noexcept {
	// Raw: a ratio of frame counts, made as the playback's integer quotient
	return Ratio::from_raw(detail::saturate((uint64_t{1} << 24) * sample_frames / note_frames));
}

/// @brief A synced stretch that also undoes a manual pitch, saturated.
/// @param ratio The synced ratio, UQ8.24.
/// @param neutral The increment that plays the sample at its natural pitch, UQ8.24.
/// @param increment The increment it plays at, UQ8.24; not 0.
/// @return @p ratio * @p neutral / @p increment, UQ8.24.
[[nodiscard]] constexpr Ratio undo_pitch(Ratio ratio, Increment neutral, Increment increment) noexcept {
	// Raw: base's fixed point has no 64-bit product and quotient of UQ words, and the playback's is the contract
	return Ratio::from_raw(detail::saturate(uint64_t{ratio.raw()} * neutral.raw() / increment.raw()));
}

/// @brief The increment that fits a sample into a synced note by its pitch, saturated.
/// @param increment The increment, UQ8.24.
/// @param sample_frames The sample's length at the system rate, frames.
/// @param note_frames The note's length, frames; not 0.
/// @return @p increment * sample / note, UQ8.24.
[[nodiscard]] constexpr Increment sync_pitch(Increment increment, uint32_t sample_frames,
                                             uint32_t note_frames) noexcept {
	// Raw: an increment scaled by a ratio of frame counts, as the playback's integer product and quotient
	return Increment::from_raw(detail::saturate(uint64_t{increment.raw()} * sample_frames / note_frames));
}

/// @brief The frames a synced note lasts, floored.
/// @param tick_length The transport's tick, UQ32.32 frames; the product wraps as the clock's does.
/// @param ticks The note's length in ticks.
/// @return The frames.
[[nodiscard]] constexpr uint32_t note_frames(uint64_t tick_length, uint32_t ticks) noexcept {
	return static_cast<uint32_t>((tick_length * ticks) >> 32);
}

} // namespace deluge::dsp::fixed::timestretch
