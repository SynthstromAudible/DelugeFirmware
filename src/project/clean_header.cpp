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
#include "serialization/schema/walk_context.h"
#include "serialization/tree.h"
#include "serialization/value.h"

#include <cstdint>
#include <expected>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

namespace deluge::project {

namespace sch = serialization::schema;
using serialization::Value;

Value make_clean_document(std::string_view kind, std::string_view firmware, Value body) {
	Value header = Value::makeMap();
	header.set("kind", Value::makeScalar(std::string{kind}));
	header.set("schema", Value::makeNumber(kSchemaRevision));
	header.set("firmware", Value::makeScalar(std::string{firmware}));
	Value root = Value::makeMap();
	root.set(std::string{kCleanHeaderKey}, std::move(header));
	root.set(std::string{kind}, std::move(body));
	return root;
}

std::expected<const Value*, sch::LoadError> clean_body(const Value& root, std::string_view kind,
                                                       sch::WalkContext& walk) {
	const Value* head = root.isMap() ? root.find(kCleanHeaderKey) : nullptr;
	if (head == nullptr || !head->isMap()) {
		return std::unexpected(sch::LoadError{.kind = sch::LoadError::Kind::NOT_A_DOCUMENT, .path = {}});
	}
	const std::string* named = serialization::text_of(head->find("kind"));
	if (named == nullptr || *named != kind) {
		return std::unexpected(sch::LoadError{.kind = sch::LoadError::Kind::WRONG_KIND, .path = "deluge/kind"});
	}
	if (serialization::int_of(head->find("schema")) != std::optional<int32_t>{static_cast<int32_t>(kSchemaRevision)}) {
		walk.enter(kCleanHeaderKey);
		walk.enter("schema");
		walk.note(sch::LoadNote::Kind::SchemaRevisionDiffers);
		walk.leave();
		walk.leave();
	}
	const Value* body = root.find(kind);
	if (body == nullptr) {
		return std::unexpected(sch::LoadError{.kind = sch::LoadError::Kind::NOT_A_DOCUMENT, .path = std::string{kind}});
	}
	return body;
}

} // namespace deluge::project
