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
#include "instruments/float/rows/tone_codec.h"
#include "serialization/tree.h"
#include "serialization/value.h"
#include "synth/pool/filter_amp_stage.h"
#include "synth/pool/shaper_stage.h"
#include "synth/pool/tone.h"

#include <array>
#include <cstddef>
#include <optional>
#include <string>
#include <string_view>

namespace deluge::instruments::fp {

namespace {

using synth::fp::FilterAmpPath;
using synth::fp::ShaperKind;

/// The words a state writes for each enum value, in the enum's order.
constexpr std::array<std::string_view, 7> kShaperWords{"none", "fold", "fold2", "parabolic", "table", "crush", "drive"};
constexpr std::array<std::string_view, 3> kFilterAmpWords{"svfAmp", "lpgFollow", "lpgStrike"};

static_assert(static_cast<std::size_t>(ShaperKind::Drive) + 1 == kShaperWords.size());
static_assert(static_cast<std::size_t>(FilterAmpPath::LpgStrike) + 1 == kFilterAmpWords.size());

/// The enum value @p node names, or nullopt.
template <class E, std::size_t N>
[[nodiscard]] std::optional<E> read_word(const std::array<std::string_view, N>& words,
                                         const serialization::Value* node) {
	const std::string* text = serialization::text_of(node);
	if (text == nullptr) {
		return std::nullopt;
	}
	for (std::size_t i = 0; i < N; ++i) {
		if (*text == words[i]) {
			return static_cast<E>(i);
		}
	}
	return std::nullopt;
}

/// The word @p words gives the enum value @p value, as a state's scalar.
template <class E, std::size_t N>
[[nodiscard]] serialization::Value word(const std::array<std::string_view, N>& words, E value) {
	return serialization::Value::makeScalar(std::string{words[static_cast<std::size_t>(value)]});
}

} // namespace

void encode_tone(const synth::fp::ToneSound& tone, serialization::Value& map) {
	if (tone.shaper != ShaperKind::None) {
		map.set("shaper", word(kShaperWords, tone.shaper));
	}
	if (tone.filter_amp != FilterAmpPath::SvfAmp) {
		map.set("filterAmp", word(kFilterAmpWords, tone.filter_amp));
	}
}

void decode_tone(const serialization::Value& map, synth::fp::ToneSound& tone) {
	if (const auto shaper = read_word<ShaperKind>(kShaperWords, map.find("shaper"))) {
		tone.shaper = *shaper;
	}
	if (const auto path = read_word<FilterAmpPath>(kFilterAmpWords, map.find("filterAmp"))) {
		tone.filter_amp = *path;
	}
}

} // namespace deluge::instruments::fp
