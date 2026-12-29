#include "serialization/parse_json.h"
#include "serialization/write_json.h"

#include <string_view>

#include <cppspec.hpp>

import deluge.serialization.value;

using deluge::serialization::parse_json;
using deluge::serialization::Value;

namespace {
bool survives(std::string_view text) {
	auto parsed = parse_json(text);
	auto again = parse_json(deluge::serialization::write_json(*parsed));
	return parsed && again && *again == *parsed;
}
} // namespace

// clang-format off
describe write_json("writing a document tree as JSON", ${
	it("writes a tree that parses back to itself", _ {
		expect(survives(R"({"song": {"a": 1, "b": "96", "c": true, "d": null}})")).to_equal(true);
		expect(survives(R"({"sections": [{"section": {"id": 0}}, {"section": {"id": 1}}]})")).to_equal(true);
		expect(survives(R"({"x": 1, "x": 2})")).to_equal(true);          // duplicate keys kept, in order
		expect(survives(R"({"m": {}, "a": []})")).to_equal(true);
	});

	it("escapes text JSON cannot hold raw", _ {
		auto map = Value::make_map();
		map.set("name", Value::make_text("a \"quoted\" back\\slash\tand tab"));
		auto back = parse_json(deluge::serialization::write_json(map));
		expect(back->find("name")->str()).to_equal(std::string("a \"quoted\" back\\slash\tand tab"));
	});

	it("writes one entry per line, tab-indented", _ {
		auto map = Value::make_map();
		map.set("a", Value::make_integer(1));
		map.set("b", Value::make_text("x"));
		expect(deluge::serialization::write_json(map)).to_equal(std::string("{\n\t\"a\": 1,\n\t\"b\": \"x\"\n}\n"));
	});
	it("writes a number as written, a real at its width, and the literals bare", _ {
		auto map = Value::make_map();
		map.set("a", Value::make_number_text("1.50"));
		map.set("b", Value::make_real(0.1F));
		map.set("c", Value::make_bool(false));
		map.set("d", Value::make_null());
		expect(deluge::serialization::write_json(map))
		    .to_equal(std::string("{\n\t\"a\": 1.50,\n\t\"b\": 0.1,\n\t\"c\": false,\n\t\"d\": null\n}\n"));
	});
});

CPPSPEC_SPEC(write_json)
