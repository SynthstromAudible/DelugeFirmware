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

#include "project/codec.h"
#include "project/groove.h"
#include "project/reverb_settings.h"
#include "project/scale_settings.h"
#include "project/transport.h"

import std.compat;
import deluge.music.core;
import deluge.serialization.value;

// Transitional, removed by B: the song records' codecs on Value subtrees, for today's legacy load and save.

namespace deluge::project {

// The song-level records. Each encode returns a Map of the record's entries, which the song's Map takes in; each
// decode reads them from the song's Map (the reverb from its own `reverb` Map), keeping any value the file lacks.

/// @brief The tempo: `timePerTimerTick` and `timerTickFraction` (the tick length's high and low 32 bits) and
/// `inputTickMagnitude` (the magnitude plus its sync-scaling offset).
/// @param transport The tempo to encode.
/// @return The record's entries, as a Map.
[[nodiscard]] serialization::Value encode(const Transport& transport);
[[nodiscard]] std::expected<void, LoadError> decode(const serialization::Value& song, Transport& transport);

/// @brief The swing: `swingAmount` (−49..49) and `swingInterval`, a sync level stored relative to
/// @p input_tick_magnitude.
/// @param groove               The swing to encode.
/// @param input_tick_magnitude The magnitude the swing interval's sync level is stored relative to.
/// @return The record's entries, as a Map.
[[nodiscard]] serialization::Value encode(const Groove& groove, int32_t input_tick_magnitude);
[[nodiscard]] std::expected<void, LoadError> decode(const serialization::Value& song, Groove& groove,
                                                    const DecodeContext& context);

/// @brief Which firmware wrote a song: the shape its key and scales are in.
enum class SongSource : uint8_t {
	MainXml,  ///< main's XML: `rootNote`, the `modeNotes` list and `scales` (`userScale`, `disabledPresetScales`, bits)
	NextJson, ///< next's JSON: `key` (`tuning`, `root`, `mode`) and `scales` (`user`, `disabled` scale ids)
};

/// @brief The key and scales, in next's shape: `key` {`tuning`: "12-edo", `root`, `mode`: [pitch classes]} and
///        `scales` {`user`: [pitch classes], `disabled`: [scale ids of @p registry]}.
/// @param scale    The key and scales to encode.
/// @param registry The scales the disabled ones are named from.
/// @return The record's entries, as a Map.
[[nodiscard]] serialization::Value encode(const ScaleSettings& scale, const music::ScaleRegistry& registry);

/// @brief Reads the key and scales of @p song in @p source's shape, each only where present: JSON in main's shape reads
///        as no key, so the song keeps the one it has (a new song's). A key in a tuning this firmware does not have, or
///        one that is no map, is the new-song key; a missing tuning is 12-EDO.
///        Mode and user notes are read ascending (PitchClassSet::add_ascending); an unknown scale id is ignored; the
///        disabled scales are read as they are, all of them included (only a new song re-enables one).
[[nodiscard]] std::expected<void, LoadError> decode(const serialization::Value& song, SongSource source,
                                                    const music::ScaleRegistry& registry, ScaleSettings& scale);

/// @brief A `key` value: its tuning, root and mode.
[[nodiscard]] serialization::Value encode_key(const music::Key& key);
/// @brief The key a `key` value holds: the new-song key for another tuning or a value that is no map; the new-song
///        root or mode where it gives none.
[[nodiscard]] music::Key decode_key(const serialization::Value& key);
/// @brief Pitch classes as a list of numbers, ascending.
[[nodiscard]] serialization::Value encode_pitch_classes(music::PitchClassSet classes);
/// @brief The pitch classes a list of numbers holds, read ascending (PitchClassSet::add_ascending).
[[nodiscard]] music::PitchClassSet decode_pitch_classes(const serialization::Value& list);
/// @brief Scales of @p registry as a list of their ids, in the registry's order.
[[nodiscard]] serialization::Value encode_scale_ids(music::ScaleSet scales, const music::ScaleRegistry& registry);
/// @brief The scales of @p registry a list of ids names; an id it does not have is ignored.
[[nodiscard]] music::ScaleSet decode_scale_ids(const serialization::Value& list, const music::ScaleRegistry& registry);

/// @brief The reverb send, as the `reverb` Map's entries: the room, damping, width and filters as Q31 fractions,
/// `pan`, and the `compressor` (its sync level relative to @p input_tick_magnitude). The algorithm (`model`) is
/// the engine's and is not part of the record.
/// @param reverb               The reverb send to encode.
/// @param input_tick_magnitude The magnitude the compressor's sync level is stored relative to.
/// @return The record's entries, as a Map.
[[nodiscard]] serialization::Value encode(const ReverbSettings& reverb, int32_t input_tick_magnitude);
[[nodiscard]] std::expected<void, LoadError> decode(const serialization::Value& reverb, ReverbSettings& settings,
                                                    const DecodeContext& context);

} // namespace deluge::project
