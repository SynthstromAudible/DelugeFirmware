#include "serialization/value.h"
#include "storage/value_tree_deserializer.h"
#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include <cppspec.hpp>

// clang-format off
describe value_tree_deserializer("ValueTreeDeserializer", ${
	using deluge::serialization::Value;
	using deluge::storage::ValueTreeDeserializer;
	it("replays scalar members in order", _{
		Value clip = Value::make_map();
		clip.set("id", Value::make_text("7"));
		clip.set("section", Value::make_text("2"));
		ValueTreeDeserializer d{clip};
		d.match('{');
		expect(std::string(d.readNextTagOrAttributeName())).to_equal(std::string("id"));
		expect(d.readTagOrAttributeValueInt()).to_equal(7);
		expect(std::string(d.readNextTagOrAttributeName())).to_equal(std::string("section"));
		expect(d.readTagOrAttributeValueInt()).to_equal(2);
		expect(std::string(d.readNextTagOrAttributeName())).to_equal(std::string(""));
	});
	it("descends into a nested object and pops back", _{
		Value root = Value::make_map();
		Value inner = Value::make_map();
		inner.set("y", Value::make_text("5"));
		root.set("noteRow", std::move(inner));
		ValueTreeDeserializer d{root};
		d.match('{');
		expect(std::string(d.readNextTagOrAttributeName())).to_equal(std::string("noteRow"));
		expect(d.match('{')).to_be_true();
		expect(std::string(d.readNextTagOrAttributeName())).to_equal(std::string("y"));
		expect(d.readTagOrAttributeValueInt()).to_equal(5);
		d.exitTag();
		expect(std::string(d.readNextTagOrAttributeName())).to_equal(std::string(""));
	});
	it("match('{') returns false (no consume) on a scalar", _{
		Value m = Value::make_map();
		m.set("id", Value::make_text("7"));
		ValueTreeDeserializer d{m};
		d.match('{');
		d.readNextTagOrAttributeName();
		expect(d.match('{')).to_be_false();
		expect(d.readTagOrAttributeValueInt()).to_equal(7);
	});
	// Mirrors Song::readClipsFromFile: an array of single-key object-boxes, each box wrapping a
	// value object. Walks with `match('[')` then
	// `while (match('{') && *readNextTagOrAttributeName()) { … exitTag(nullptr,true); match('}'); }`
	// and a final `match(']')`. This FAILS if match('}')/match(']') no-op (only the first element
	// would be visited).
	it("iterates every box in an array like readClipsFromFile", _{
		Value arr = Value::make_array();
		for (const char* v : {"10", "20"}) {
			Value box = Value::make_map();
			Value clip = Value::make_map();
			clip.set("x", Value::make_text(v));
			box.set("clip", std::move(clip));
			arr.append(std::move(box));
		}
		ValueTreeDeserializer d{arr};
		std::vector<int32_t> visited;
		const char* tagName;
		expect(d.match('[')).to_be_true();
		while (d.match('{') && *(tagName = d.readNextTagOrAttributeName())) {
			expect(std::string(tagName)).to_equal(std::string("clip"));
			d.match('{'); // descend into the value object, as the clip's own readFromFile would
			expect(std::string(d.readNextTagOrAttributeName())).to_equal(std::string("x"));
			visited.push_back(d.readTagOrAttributeValueInt());
			d.exitTag(nullptr, true); // leave the value object
			d.match('}');             // leave the box
		}
		// The loop terminated because match('{') returned false on the exhausted array, and a final
		// match(']') closes the array.
		expect(d.match(']')).to_be_true();
		expect(visited.size()).to_equal(static_cast<std::size_t>(2));
		expect(visited[0]).to_equal(10);
		expect(visited[1]).to_equal(20);
	});
});

CPPSPEC_SPEC(value_tree_deserializer);
