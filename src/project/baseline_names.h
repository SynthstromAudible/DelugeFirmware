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

/// @file
/// @brief How a song file names each track element's baselines (#5425's names): a sound's `presetPatchedParams`
/// and `presetUnpatchedParams`, its routes' `presetPatchCables` and `presetPatchCablePolarities`, a kit's or audio
/// track's `presetUnpatchedParams`, a MIDI track's `presetMidiValues` keyed by CC. A route's key is the instrument's
/// (InstrumentCodec::route_key).

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace deluge::project {

/// The first of a sound's two params tables; the instrument says which of its params it holds.
inline constexpr std::string_view kPatchedParamsTag = "presetPatchedParams";
/// The second of a sound's params tables, and a kit's or audio track's only one.
inline constexpr std::string_view kUnpatchedParamsTag = "presetUnpatchedParams";
/// A sound's routes' amounts, by route key.
inline constexpr std::string_view kRouteAmountsTag = "presetPatchCables";
/// A sound's routes' polarities, by route key.
inline constexpr std::string_view kRoutePolaritiesTag = "presetPatchCablePolarities";
/// A MIDI track's CCs' baselines, by cc_key().
inline constexpr std::string_view kCcValuesTag = "presetMidiValues";

/// @brief The baseline tags a track element holds, by what the element is.
enum class BaselineHolder : uint8_t {
	Sound,      ///< a synth or a sound drum
	Kit,        ///< a kit's own effects
	AudioTrack, ///< an audio track's effects
	Midi,       ///< a MIDI track's CCs
};

/// @brief Which tags @p holder writes and reads, in the order a save writes them.
[[nodiscard]] std::span<const std::string_view> baseline_tags(BaselineHolder holder);

/// @brief Whether @p tag is one of @p holder's baseline tags.
[[nodiscard]] bool is_baseline_tag(std::string_view tag, BaselineHolder holder);

/// @brief A CC's key in `presetMidiValues`: `p` and its number.
[[nodiscard]] std::string cc_key(uint8_t cc);

/// @brief The CC @p key names: `p` and a decimal number below 128 (a MIDI track keys its expression params, pitch bend
/// and the rest, by the numbers from 120 up).
/// @return The CC, or nullopt.
[[nodiscard]] std::optional<uint8_t> cc_of_key(std::string_view key);

/// @brief A route's polarity as `presetPatchCablePolarities` spells it: `unipolar` (0) or `bipolar` (1).
[[nodiscard]] std::string_view polarity_word(uint8_t polarity);

/// @brief The polarity @p word names: 0 for `unipolar`, 1 (bipolar) for any other word, as a cable's reader takes it.
[[nodiscard]] uint8_t polarity_of_word(std::string_view word);

} // namespace deluge::project
