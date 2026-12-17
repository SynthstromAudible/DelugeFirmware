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

#include "project/song_codec.h"

#include "music/scales.h"
#include "plugin/types/sync.h"
#include "project/codec.h"
#include "project/fraction.h"

#include "project/groove.h"
#include "project/reverb_settings.h"
#include "project/scale_settings.h"
#include "project/transport.h"
#include "serialization/tree.h"
#include "serialization/value.h"

#include <algorithm>
#include <cstdint>
#include <expected>
#include <optional>
#include <string>
#include <utility>

namespace deluge::project {

using serialization::int_of;
using serialization::Value;

Value encode(const Transport& transport) {
	auto map = Value::make_map();
	map.set("timePerTimerTick", Value::make_integer(static_cast<int32_t>(transport.samples_per_timer_tick_big >> 32)));
	map.set("timerTickFraction",
	        Value::make_integer(static_cast<int32_t>(static_cast<uint32_t>(transport.samples_per_timer_tick_big))));
	map.set("inputTickMagnitude", Value::make_integer(transport.input_tick_magnitude()));
	return map;
}

std::expected<void, LoadError> decode(const Value& song, Transport& transport) {
	if (!song.is_map()) {
		return std::unexpected(LoadError::NOT_A_MAP);
	}
	if (auto high = int_of(song.find("timePerTimerTick"))) {
		transport.samples_per_timer_tick_big =
		    (transport.samples_per_timer_tick_big & uint64_t{0xFFFFFFFF}) | (static_cast<uint64_t>(*high) << 32);
	}
	if (auto low = int_of(song.find("timerTickFraction"))) {
		transport.samples_per_timer_tick_big = (transport.samples_per_timer_tick_big & (uint64_t{0xFFFFFFFF} << 32))
		                                       | static_cast<uint64_t>(static_cast<uint32_t>(*low));
	}
	if (auto magnitude = int_of(song.find("inputTickMagnitude"))) {
		transport.inside_world_tick_magnitude = *magnitude;
	}
	return {};
}

Value encode(const Groove& groove, int32_t input_tick_magnitude) {
	auto map = Value::make_map();
	map.set("swingAmount", Value::make_integer(groove.swing_amount));
	map.set("swingInterval",
	        Value::make_integer(sync_level_to_file(plugin::index_of(groove.swing_interval), input_tick_magnitude)));
	return map;
}

std::expected<void, LoadError> decode(const Value& song, Groove& groove, const DecodeContext& context) {
	if (!song.is_map()) {
		return std::unexpected(LoadError::NOT_A_MAP);
	}
	if (auto amount = int_of(song.find("swingAmount"))) {
		// Narrowed to the field first, then clamped, as the song reader always has.
		groove.swing_amount = std::clamp(static_cast<int8_t>(*amount), int8_t{-49}, int8_t{49});
	}
	if (auto interval = int_of(song.find("swingInterval"))) {
		const int32_t level = sync_level_from_file(static_cast<uint8_t>(*interval), // wraps, as the reader always has
		                                           context.input_tick_magnitude);
		groove.swing_interval = plugin::sync_level_from_index(static_cast<uint8_t>(std::min(level, int32_t{9})));
	}
	return {};
}

namespace {

/// @brief Reads main's key and scales: `rootNote`, `modeNotes` and `scales`' bit fields, each only where present.
void decode_main(const Value& song, const music::ScaleRegistry& registry, ScaleSettings& scale) {
	if (auto root = int_of(song.find("rootNote"))) {
		scale.key.root = static_cast<int16_t>(*root);
	}
	if (const Value* modeNotes = song.find("modeNotes")) {
		scale.key.mode.clear();
		for (const Value* note : serialization::elements_named(*modeNotes, "modeNote")) {
			scale.key.mode.add_ascending(static_cast<uint8_t>(int_of(note).value_or(0)));
		}
	}
	if (const Value* scales = song.find("scales"); scales != nullptr && scales->is_map()) {
		if (auto bits = int_of(scales->find("userScale"))) {
			scale.user_scale_notes = music::PitchClassSet::from_bits(static_cast<uint16_t>(*bits));
		}
		if (auto bits = int_of(scales->find("disabledPresetScales"))) {
			scale.disabled_scales = registry.set_from_bits(static_cast<uint64_t>(*bits));
		}
	}
}

/// @brief Reads next's key and scales, each only where present.
void decode_next(const Value& song, const music::ScaleRegistry& registry, ScaleSettings& scale) {
	if (const Value* key = song.find("key")) {
		scale.key = decode_key(*key);
	}
	if (const Value* scales = song.find("scales"); scales != nullptr && scales->is_map()) {
		if (const Value* user = scales->find("user")) {
			scale.user_scale_notes = decode_pitch_classes(*user);
		}
		if (const Value* disabled = scales->find("disabled")) {
			scale.disabled_scales = decode_scale_ids(*disabled, registry);
		}
	}
}

} // namespace

Value encode_key(const music::Key& key) {
	auto map = Value::make_map();
	map.set("tuning", Value::make_text(std::string{music::kTwelveEdo}));
	map.set("root", Value::make_integer(key.root));
	map.set("mode", encode_pitch_classes(key.mode));
	return map;
}

music::Key decode_key(const Value& key) {
	music::Key read = new_song_key();
	if (!key.is_map()) {
		return read;
	}
	if (const std::string* tuning = serialization::text_of(key.find("tuning"));
	    tuning != nullptr && *tuning != music::kTwelveEdo) {
		return read; // a tuning this firmware does not have
	}
	if (auto root = int_of(key.find("root"))) {
		read.root = static_cast<int16_t>(*root);
	}
	if (const Value* mode = key.find("mode")) {
		read.mode = decode_pitch_classes(*mode);
	}
	return read;
}

Value encode_pitch_classes(music::PitchClassSet classes) {
	auto list = Value::make_array();
	for (const uint8_t pc : classes) {
		list.append(Value::make_integer(pc));
	}
	return list;
}

music::PitchClassSet decode_pitch_classes(const Value& list) {
	music::PitchClassSet classes;
	if (!list.is_array()) {
		return classes;
	}
	for (const Value& item : list.items()) {
		classes.add_ascending(static_cast<uint8_t>(int_of(&item).value_or(0)));
	}
	return classes;
}

Value encode_scale_ids(music::ScaleSet scales, const music::ScaleRegistry& registry) {
	auto list = Value::make_array();
	for (const music::ScaleId id : registry.ids()) {
		if (scales.contains(id)) {
			list.append(Value::make_text(std::string{registry.get(id).id}));
		}
	}
	return list;
}

music::ScaleSet decode_scale_ids(const Value& list, const music::ScaleRegistry& registry) {
	music::ScaleSet scales;
	if (!list.is_array()) {
		return scales;
	}
	for (const Value& item : list.items()) {
		if (const std::string* id = serialization::text_of(&item)) {
			if (const std::optional<music::ScaleId> found = registry.find(*id)) {
				scales.add(*found);
			}
		}
	}
	return scales;
}

Value encode(const ScaleSettings& scale, const music::ScaleRegistry& registry) {
	auto map = Value::make_map();
	map.set("key", encode_key(scale.key));
	auto scales = Value::make_map();
	scales.set("user", encode_pitch_classes(scale.user_scale_notes));
	scales.set("disabled", encode_scale_ids(scale.disabled_scales, registry));
	map.set("scales", std::move(scales));
	return map;
}

std::expected<void, LoadError> decode(const Value& song, SongSource source, const music::ScaleRegistry& registry,
                                      ScaleSettings& scale) {
	if (!song.is_map()) {
		return std::unexpected(LoadError::NOT_A_MAP);
	}
	if (source == SongSource::MainXml) {
		decode_main(song, registry, scale);
	}
	else {
		decode_next(song, registry, scale);
	}
	return {};
}

Value encode(const ReverbSettings& reverb, int32_t input_tick_magnitude) {
	auto map = Value::make_map();
	map.set("roomSize", Value::make_integer(q31_of(reverb.room_size)));
	map.set("dampening", Value::make_integer(q31_of(reverb.damping)));
	map.set("width", Value::make_integer(q31_of(reverb.width)));
	map.set("hpf", Value::make_integer(q31_of(reverb.hpf)));
	map.set("lpf", Value::make_integer(q31_of(reverb.lpf)));
	map.set("pan", Value::make_integer(reverb.pan));
	map.set("model", Value::make_integer(std::to_underlying(reverb.model)));
	auto compressor = Value::make_map();
	compressor.set("attack", Value::make_integer(reverb.sidechain_attack));
	compressor.set("release", Value::make_integer(reverb.sidechain_release));
	compressor.set("volume", Value::make_integer(reverb.sidechain_volume));
	compressor.set("shape", Value::make_integer(reverb.sidechain_shape));
	compressor.set("syncLevel", Value::make_integer(
	                                sync_level_to_file(plugin::index_of(reverb.sidechain_sync), input_tick_magnitude)));
	map.set("compressor", std::move(compressor));
	return map;
}

std::expected<void, LoadError> decode(const Value& reverb, ReverbSettings& settings, const DecodeContext& context) {
	if (!reverb.is_map()) {
		return std::unexpected(LoadError::NOT_A_MAP);
	}
	if (auto q = int_of(reverb.find("roomSize"))) {
		settings.room_size = fraction_of(*q);
	}
	if (auto q = int_of(reverb.find("dampening"))) {
		settings.damping = fraction_of(*q);
	}
	if (auto q = int_of(reverb.find("width"))) {
		// Firmware 2.1.0-beta1 and its alphas saved full width as INT32_MIN.
		settings.width = fraction_of(*q == INT32_MIN ? INT32_MAX : *q);
	}
	if (auto q = int_of(reverb.find("hpf"))) {
		settings.hpf = fraction_of(*q);
	}
	if (auto q = int_of(reverb.find("lpf"))) {
		settings.lpf = fraction_of(*q);
	}
	if (auto pan = int_of(reverb.find("pan"))) {
		settings.pan = *pan;
	}
	// A song saved before the reverb had a choice of algorithm plays freeverb, the only one there was.
	settings.model = ReverbModel::FREEVERB;
	if (auto model = int_of(reverb.find("model"));
	    model && *model >= 0 && *model <= std::to_underlying(ReverbModel::DIGITAL)) {
		settings.model = static_cast<ReverbModel>(*model);
	}
	if (const Value* compressor = reverb.find("compressor"); compressor != nullptr && compressor->is_map()) {
		if (auto v = int_of(compressor->find("attack"))) {
			settings.sidechain_attack = *v;
		}
		if (auto v = int_of(compressor->find("release"))) {
			settings.sidechain_release = *v;
		}
		if (auto v = int_of(compressor->find("volume"))) {
			settings.sidechain_volume = *v;
		}
		if (auto v = int_of(compressor->find("shape"))) {
			settings.sidechain_shape = *v;
		}
		if (auto v = int_of(compressor->find("syncLevel"))) {
			const int32_t level = sync_level_from_file(*v, context.input_tick_magnitude);
			settings.sidechain_sync = plugin::sync_level_from_index(static_cast<uint8_t>(std::min(level, int32_t{9})));
		}
	}
	return {};
}

} // namespace deluge::project
