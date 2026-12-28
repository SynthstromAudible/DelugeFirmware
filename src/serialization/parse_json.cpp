#include "serialization/parse_json.h"
#include "serialization/schema/json_reader.h"
#include "serialization/schema/report.h"
import deluge.serialization.value;

import std.compat;

namespace deluge::serialization {

std::expected<Value, ParseError> parse_json(std::string_view json) {
	TextSource source{json};
	schema::JsonReader in{source};
	Value root = in.value();
	if (!in.done()) {
		return std::unexpected(in.error().value_or(ParseError{.line = 1, .column = 1}));
	}
	return root;
}

} // namespace deluge::serialization
