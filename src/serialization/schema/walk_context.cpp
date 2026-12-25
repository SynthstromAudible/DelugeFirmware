#include "serialization/schema/walk_context.h"

import std.compat;

import deluge.base.text.number_format;

namespace deluge::serialization::schema {

std::string WalkContext::path() const {
	std::string joined;
	for (const Step& step : path_) {
		if (!joined.empty()) {
			joined += '/';
		}
		if (const auto* key = std::get_if<std::string_view>(&step)) {
			joined += *key;
		}
		else if (const auto* index = std::get_if<std::size_t>(&step)) {
			joined += deluge::base::text::int_text(*index);
		}
		else {
			joined += std::get<std::string>(step);
		}
	}
	return joined;
}

} // namespace deluge::serialization::schema
