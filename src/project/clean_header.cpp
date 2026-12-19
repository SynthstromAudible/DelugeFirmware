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

#include "project/clean_header.h"

#include "serialization/schema/report.h"
#include "serialization/schema/value_writer.h"
#include "serialization/schema/walk_context.h"
#include "serialization/schema/writer.h"
#include "serialization/tree.h"
#include "serialization/value.h"

import std.compat;

namespace deluge::project {

namespace sch = serialization::schema;
using serialization::Value;

Value make_clean_document(std::string_view kind, std::string_view firmware, Value body) {
	sch::ValueWriter out;
	write_clean_document(out, kind, firmware, [&](sch::Writer& into) { into.value(body); });
	return std::move(out).take();
}

namespace detail {

void write_clean_header(sch::Writer& out, std::string_view kind, std::string_view firmware) {
	out.begin_record();
	out.key(kCleanHeaderKey);
	out.begin_record();
	out.key("kind");
	out.text(kind);
	out.key("schema");
	out.integer(kSchemaRevision);
	out.key("firmware");
	out.text(firmware);
	out.end_record();
}

std::expected<void, sch::LoadError> check_header(const Value* head, std::string_view kind, sch::WalkContext& walk) {
	if (head == nullptr || !head->is_map()) {
		return std::unexpected(sch::LoadError{.kind = sch::LoadError::Kind::NotADocument, .path = {}});
	}
	const std::string* named = serialization::text_of(head->find("kind"));
	if (named == nullptr || *named != kind) {
		return std::unexpected(sch::LoadError{.kind = sch::LoadError::Kind::WrongKind, .path = "deluge/kind"});
	}
	if (serialization::int_of(head->find("schema")) != std::optional<int32_t>{static_cast<int32_t>(kSchemaRevision)}) {
		walk.enter(kCleanHeaderKey);
		walk.enter("schema");
		walk.note(sch::LoadNote::Kind::SchemaRevisionDiffers);
		walk.leave();
		walk.leave();
	}
	return {};
}

} // namespace detail

} // namespace deluge::project
