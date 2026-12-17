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

#include "project/baseline_names.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>

namespace deluge::project {

namespace {

/// The numbers a MIDI track keys its params by: the real CCs, then its expression params.
constexpr uint32_t kCcCount = 128;
constexpr std::string_view kUnipolarWord = "unipolar";
constexpr std::string_view kBipolarWord = "bipolar";

constexpr std::array<std::string_view, 4> kSoundTags{kFirstBlockParamsTag, kRestParamsTag, kRouteAmountsTag,
                                                     kRoutePolaritiesTag};
constexpr std::array<std::string_view, 1> kEffectsTags{kRestParamsTag};
constexpr std::array<std::string_view, 1> kMidiTags{kCcValuesTag};

} // namespace

std::span<const std::string_view> baseline_tags(BaselineHolder holder) {
	switch (holder) {
	case BaselineHolder::Sound:
		return kSoundTags;
	case BaselineHolder::Kit:
	case BaselineHolder::AudioTrack:
		return kEffectsTags;
	case BaselineHolder::Midi:
		return kMidiTags;
	}
	return {};
}

bool is_baseline_tag(std::string_view tag, BaselineHolder holder) {
	return std::ranges::contains(baseline_tags(holder), tag);
}

std::string cc_key(uint8_t cc) {
	return "p" + std::to_string(cc);
}

std::optional<uint8_t> cc_of_key(std::string_view key) {
	if (key.size() < 2 || key.front() != 'p') {
		return std::nullopt;
	}
	uint32_t cc = 0;
	const char* const end = key.data() + key.size();
	const auto [stop, error] = std::from_chars(key.data() + 1, end, cc, 10);
	if (error != std::errc{} || stop != end || cc >= kCcCount) {
		return std::nullopt;
	}
	return static_cast<uint8_t>(cc);
}

std::string_view polarity_word(uint8_t polarity) {
	return polarity == 0 ? kUnipolarWord : kBipolarWord;
}

uint8_t polarity_of_word(std::string_view word) {
	return word == kUnipolarWord ? 0 : 1;
}

} // namespace deluge::project
