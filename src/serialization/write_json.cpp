#include "serialization/write_json.h"

import std;
import deluge.serialization.json;
import deluge.serialization.value;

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
