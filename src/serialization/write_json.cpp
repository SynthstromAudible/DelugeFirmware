#include "serialization/write_json.h"
import deluge.serialization.json;
import deluge.serialization.value;

import std;

namespace deluge::serialization {

std::string write_json(const Value& document) {
	StringSink sink;
	{
		schema::JsonWriter out{sink};
		out.value(document);
	}
	return std::move(sink).take();
}

} // namespace deluge::serialization
