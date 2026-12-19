#include "serialization/write_json.h"
#include "serialization/schema/json_writer.h"
#include "serialization/sink.h"
#include "serialization/value.h"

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
