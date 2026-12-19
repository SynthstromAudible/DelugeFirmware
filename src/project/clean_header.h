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

#include "serialization/schema/descriptor.h"
#include "serialization/schema/json_codec.h"
#include "serialization/schema/json_reader.h"
#include "serialization/schema/json_writer.h"
#include "serialization/schema/reader.h"
#include "serialization/schema/report.h"
#include "serialization/schema/traversal.h"
#include "serialization/schema/value_reader.h"
#include "serialization/schema/walk_context.h"
#include "serialization/schema/writer.h"
#include "serialization/sink.h"
#include "serialization/source.h"
#include "serialization/value.h"

import std.compat;

namespace deluge::project {

/// @brief The schema revision this firmware's documents record. Every change to the schema bumps it; the schema-lock
/// gate (tests/golden/schema/schema.lock.json) holds the two together.
inline constexpr uint32_t kSchemaRevision = 14;

/// @brief The key of a clean document's header.
inline constexpr std::string_view kCleanHeaderKey = "deluge";

namespace detail {

/// @brief Open a clean document's root record and write its header: `{"deluge": {"kind", "schema", "firmware"}`.
void write_clean_header(serialization::schema::Writer& out, std::string_view kind, std::string_view firmware);

/// @brief Check a clean document's header @p head against @p kind; a header of another revision is noted.
/// @return Nothing; or NotADocument (no header, or one that is no record) or WrongKind.
[[nodiscard]] std::expected<void, serialization::schema::LoadError>
check_header(const serialization::Value* head, std::string_view kind, serialization::schema::WalkContext& walk);

} // namespace detail

/// @brief Write a clean document of @p kind through @p out: the header, then the body @p body writes under the kind's
/// own key.
/// @param out Where it is written: a tree, or a stream.
/// @param kind The document's kind (`song`, `preset`, `midiDevice`, …).
/// @param firmware The firmware writing it.
/// @param body Writes the body's value: called once with @p out.
template <typename Body>
void write_clean_document(serialization::schema::Writer& out, std::string_view kind, std::string_view firmware,
                          const Body& body) {
	detail::write_clean_header(out, kind, firmware);
	out.key(kind);
	body(out);
	out.end_record();
}

/// @brief A clean document of @p kind: the header, then @p body under the kind's own key.
/// @param kind The document's kind (`song`, `preset`, `midiDevice`, …).
/// @param firmware The firmware writing it.
/// @param body The document's body.
/// @return The document.
[[nodiscard]] serialization::Value make_clean_document(std::string_view kind, std::string_view firmware,
                                                       serialization::Value body);

/// @brief The JSON text of a clean document of @p kind, written through a JsonWriter.
template <typename Body>
[[nodiscard]] std::string write_clean_json(std::string_view kind, std::string_view firmware, const Body& body) {
	serialization::StringSink sink;
	{
		serialization::schema::JsonWriter out{sink};
		write_clean_document(out, kind, firmware, body);
	}
	return std::move(sink).take();
}

/// @brief A clean document of @p kind read as @p R through @p schema, from @p in.
///
/// The root record's keys are read in order: the first `deluge` key is the header, the first key named @p kind the
/// body, every other key passed over. A body before its header is held as a tree until the header is read.
/// @param in Where the document is read: a tree, or a stream.
/// @param kind The kind it must be.
/// @param schema The body's schema.
/// @param walk The walk to read it in: its caller context is the plugin nodes'.
/// @return The record and its report; or why it could not be read: NotADocument (no header, or no body), WrongKind,
///         or the body's own error.
template <typename R>
[[nodiscard]] std::expected<serialization::schema::Loaded<R>, serialization::schema::LoadError>
read_clean_document(serialization::schema::Reader& in, std::string_view kind, serialization::schema::Schema<R> schema,
                    serialization::schema::WalkContext walk = {}) {
	namespace sch = serialization::schema;
	const auto not_a_document = [](std::string path) {
		return std::unexpected(sch::LoadError{.kind = sch::LoadError::Kind::NotADocument, .path = std::move(path)});
	};
	if (in.peek() != sch::Token::Record) {
		(void)in.value();
		return not_a_document({});
	}
	R record;
	const auto read_body = [&](sch::Reader& body) {
		walk.enter(kind);
		auto done = sch::decode_record(*schema.desc, &record, body, walk);
		walk.leave();
		return done;
	};
	bool header = false;
	bool body = false;
	std::optional<serialization::Value> held; // a body read before its header
	in.enter_record();
	while (const auto key = in.next_key()) {
		if (!header && *key == kCleanHeaderKey) {
			const serialization::Value head = in.value();
			if (auto checked = detail::check_header(&head, kind, walk); !checked) {
				return std::unexpected(std::move(checked.error()));
			}
			header = true;
			if (held) {
				sch::ValueReader from{*held};
				if (auto done = read_body(from); !done) {
					return std::unexpected(std::move(done.error()));
				}
			}
		}
		else if (!body && *key == kind) {
			body = true;
			if (!header) {
				held = in.value();
			}
			else if (auto done = read_body(in); !done) {
				return std::unexpected(std::move(done.error()));
			}
		}
	}
	if (!header) {
		return not_a_document({});
	}
	if (!body) {
		return not_a_document(std::string{kind});
	}
	return sch::Loaded<R>{std::move(record), std::move(walk).take_report()};
}

/// @brief A clean document of @p kind read from the tree @p root.
template <typename R>
[[nodiscard]] std::expected<serialization::schema::Loaded<R>, serialization::schema::LoadError>
read_clean_document(const serialization::Value& root, std::string_view kind, serialization::schema::Schema<R> schema,
                    serialization::schema::WalkContext walk = {}) {
	serialization::schema::ValueReader in{root};
	return read_clean_document(static_cast<serialization::schema::Reader&>(in), kind, schema, std::move(walk));
}

/// @brief A clean document of @p kind read from the JSON @p text through a JsonReader; Malformed where the text is not
/// JSON, whatever the walk returned.
/// @param chunk The size of the chunks the text is read in; by default all of it at once.
template <typename R>
[[nodiscard]] std::expected<serialization::schema::Loaded<R>, serialization::schema::LoadError>
read_clean_json(std::string_view text, std::string_view kind, serialization::schema::Schema<R> schema,
                serialization::schema::WalkContext walk = {}, std::size_t chunk = serialization::schema::kWholeText) {
	serialization::TextSource source{text, chunk};
	serialization::schema::JsonReader in{source};
	return serialization::schema::unless_malformed(
	    read_clean_document(static_cast<serialization::schema::Reader&>(in), kind, schema, std::move(walk)), in);
}

} // namespace deluge::project
