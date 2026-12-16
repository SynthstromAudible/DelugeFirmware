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
/// @brief The clean documents' header: `{"deluge": {"kind", "schema", "firmware"}, "<kind>": body}`, shared by songs,
///        presets and the MIDI settings.

#include "serialization/schema/codec.h"
#include "serialization/schema/descriptor.h"
#include "serialization/schema/report.h"
#include "serialization/schema/traversal.h"
#include "serialization/schema/value_reader.h"
#include "serialization/schema/walk_context.h"
#include "serialization/value.h"

#include <cstdint>
#include <expected>
#include <string_view>
#include <utility>

namespace deluge::project {

/// @brief The schema revision this firmware's documents record. Every change to the schema bumps it; the schema-lock
/// gate (tests/golden/schema/schema.lock.json) holds the two together.
inline constexpr uint32_t kSchemaRevision = 11;

/// @brief The key of a clean document's header.
inline constexpr std::string_view kCleanHeaderKey = "deluge";

/// @brief A clean document of @p kind: the header, then @p body under the kind's own key.
/// @param kind The document's kind (`song`, `preset`, `midiDevice`, …).
/// @param firmware The firmware writing it.
/// @param body The document's body.
/// @return The document.
[[nodiscard]] serialization::Value make_clean_document(std::string_view kind, std::string_view firmware,
                                                       serialization::Value body);

/// @brief The body of a clean document of @p kind, its header checked; a document of another revision is noted.
/// @param root The document.
/// @param kind The kind it must be.
/// @param walk Where the revision note goes.
/// @return The body; or NOT_A_DOCUMENT (no header, or no body) or WRONG_KIND.
[[nodiscard]] std::expected<const serialization::Value*, serialization::schema::LoadError>
clean_body(const serialization::Value& root, std::string_view kind, serialization::schema::WalkContext& walk);

/// @brief A clean document of @p kind read as @p R through @p schema.
/// @param root The document.
/// @param kind The kind it must be.
/// @param schema The body's schema.
/// @param user The caller's data for plugin nodes; null for none.
/// @return The record and its report; or why it could not be read.
template <typename R>
[[nodiscard]] std::expected<serialization::schema::Loaded<R>, serialization::schema::LoadError>
read_clean_document(const serialization::Value& root, std::string_view kind, serialization::schema::Schema<R> schema,
                    const void* user = nullptr) {
	namespace sch = serialization::schema;
	sch::WalkContext walk{user};
	auto body = clean_body(root, kind, walk);
	if (!body) {
		return std::unexpected(std::move(body.error()));
	}
	R record;
	sch::ValueReader in{**body};
	walk.enter(kind);
	if (auto done = sch::decode_record(*schema.desc, &record, in, walk); !done) {
		return std::unexpected(std::move(done.error()));
	}
	walk.leave();
	return sch::Loaded<R>{std::move(record), std::move(walk).take_report()};
}

} // namespace deluge::project
