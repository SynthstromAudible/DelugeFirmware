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
/// @brief A sync level's field codec: written as a file stores it, relative to the song's input tick magnitude, which
/// the walk's caller context (a plugin::CodecContext) carries.

#include "plugin/plugin.h"
#include "plugin/types/sync.h"
#include "serialization/schema/descriptor.h"
#include "serialization/schema/reader.h"
#include "serialization/schema/report.h"
#include "serialization/schema/typed_ops.h"
#include "serialization/schema/walk_context.h"
#include "serialization/schema/writer.h"

import std.compat;

import deluge.base.text.number_format;

namespace deluge::plugin {
namespace detail {

inline void write_sync_level(const SyncLevel& level, const serialization::schema::ScalarRule& /*rule*/,
                             serialization::schema::Writer& out, const CodecContext& context) {
	out.integer(sync_level_to_file(index_of(level), context.input_tick_magnitude));
}

inline std::expected<void, serialization::schema::LoadError::Kind>
read_sync_level(SyncLevel& level, const serialization::schema::ScalarRule& /*rule*/, serialization::schema::Reader& in,
                serialization::schema::WalkContext& /*context*/, const CodecContext& codec) {
	const std::optional<int64_t> file = in.integer();
	if (!file) {
		return std::unexpected(serialization::schema::LoadError::Kind::WrongType);
	}
	const auto word = static_cast<int32_t>(std::clamp<int64_t>(*file, 0, kMaxSyncLevel + codec.input_tick_magnitude));
	level = sync_level_from_index(sync_level_from_file(word, codec.input_tick_magnitude));
	return {};
}

/// A sync type as the number it is: a byte, or a SyncType.
template <typename T>
concept sync_type_number = std::same_as<T, uint8_t> || std::same_as<T, SyncType>;

template <sync_type_number T>
void write_sync_type(const T& type, const serialization::schema::ScalarRule& rule, serialization::schema::Writer& out) {
	const std::string word = deluge::base::text::int_text(static_cast<uint8_t>(type));
	if (std::ranges::contains(rule.words, std::string_view{word})) {
		out.text(word);
	}
	else {
		out.integer(static_cast<uint8_t>(type)); // a type with no word: reading it back fails at its path
	}
}

template <sync_type_number T>
std::expected<void, serialization::schema::LoadError::Kind>
read_sync_type(T& type, const serialization::schema::ScalarRule& rule, serialization::schema::Reader& in,
               serialization::schema::WalkContext& context) {
	const std::optional<std::string> word = in.text();
	if (!word) {
		return std::unexpected(serialization::schema::LoadError::Kind::WrongType);
	}
	if (!std::ranges::contains(rule.words, std::string_view{*word})) {
		context.note(serialization::schema::LoadNote::Kind::UnknownWord);
		return {};
	}
	uint8_t number = 0;
	std::from_chars(word->data(), word->data() + word->size(), number);
	type = static_cast<T>(number);
	return {};
}

} // namespace detail

/// @brief A sync level's codec: its file value relative to the walk's CodecContext (0 for none). Its form is
/// `syncLevel`.
inline constexpr serialization::schema::ScalarCodec kSyncLevelCodec =
    serialization::schema::scalar_codec_of<&detail::write_sync_level, &detail::read_sync_level>("syncLevel");

/// @brief A sync type's codec, over a byte or a SyncType: written as its word, the number it is (\`0\`, \`10\`,
/// \`19\`), as its row's choices name it; a word the row does not name reads as nothing, noted. Its form is
/// \`syncType\`.
template <detail::sync_type_number T>
inline constexpr serialization::schema::ScalarCodec kSyncTypeCodec =
    serialization::schema::scalar_codec_of<&detail::write_sync_type<T>, &detail::read_sync_type<T>>("syncType");

} // namespace deluge::plugin
