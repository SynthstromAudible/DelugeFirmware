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

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>

constexpr int32_t kMaxTimeSignatureGroups = 16;
constexpr int32_t kMinTimeSignatureBeats = 1;
constexpr int32_t kMaxTimeSignatureBeats = 32;

/// A bar's time signature: how many beats, of which note value, and optionally how its beats are grouped (7/4 as
/// 3+4). The grid lays a clip out bar by bar from it. Written to file as "7/4", or "7/4:3+4" with grouping.
struct TimeSignature {
	uint8_t beats = 4;
	/// The beat's note value: 2, 4, 8 or 16.
	uint8_t unit = 4;
	/// 0 means no grouping: the bar is one group.
	uint8_t numGroups = 0;
	/// Beats in each group. Only the first numGroups count, and they sum to beats.
	std::array<uint8_t, kMaxTimeSignatureGroups> groups{};

	/// 4/4 without grouping, which behaves exactly as the Deluge always has.
	[[nodiscard]] bool isDefault() const { return beats == 4 && unit == 4 && numGroups == 0; }
	[[nodiscard]] bool isValid() const;

	/// The bar's length in ticks, given the length of a 4/4 bar (Song::getBarLength()).
	[[nodiscard]] uint32_t barLength(uint32_t fourFourBarLength) const { return beats * fourFourBarLength / unit; }
	/// The length in ticks of group i, given the length of a 4/4 bar.
	[[nodiscard]] uint32_t groupLength(int32_t i, uint32_t fourFourBarLength) const {
		return groups[i] * fourFourBarLength / unit;
	}
	/// A countdown of sixteenths (> 0) in this time signature's bars, rounded up, while more than a bar is left, then
	/// in its beats, rounded up. Positive for bars, negative for beats.
	[[nodiscard]] int32_t countdownFromSixteenths(int32_t sixteenths) const;

	/// Writes "7/4" or "7/4:3+4", NUL-terminated if there's room. Returns the characters written, excluding the NUL.
	size_t toString(char* buffer, size_t size) const;
	/// The time signature the text describes, or nothing if it isn't a valid one.
	static std::optional<TimeSignature> parse(std::string_view text);

	bool operator==(const TimeSignature&) const = default;
};
