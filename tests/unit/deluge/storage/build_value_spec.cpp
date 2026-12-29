#include "storage/build_value.h"
#include "storage/value_tree_deserializer.h"
#include <cstddef>
#include <string>
#include <utility>

#include <cppspec.hpp>

import deluge.serialization.value;

// clang-format off
describe build_value("deluge::storage::buildValue", ${
	using deluge::serialization::Value;
	using deluge::storage::ValueTreeDeserializer;
	using deluge::storage::buildValue;
	it("round-trips a tree through the adapter", _{
		Value clip = Value::make_map();
		clip.set("id", Value::make_text("7"));
		Value nr = Value::make_map();
		nr.set("y", Value::make_text("5"));
		clip.set("noteRow", std::move(nr));

		ValueTreeDeserializer d{clip};
		d.match('{');                                  // position at the map, as the loader will
		Value rebuilt = buildValue(d);
		expect(rebuilt.find("id")->str()).to_equal(std::string("7"));
		expect(rebuilt.find("noteRow")->is_map()).to_be_true();
		expect(rebuilt.find("noteRow")->find("y")->str()).to_equal(std::string("5"));
		expect(rebuilt.entries()[0].first).to_equal(std::string("id"));       // order preserved
		expect(rebuilt.entries()[1].first).to_equal(std::string("noteRow"));
	});

	it("round-trips an array of multi-key element objects, in order", _{
		Value song = Value::make_map();
		song.set("name", Value::make_text("Track"));

		Value clips = Value::make_array();
		Value clip0 = Value::make_map();
		clip0.set("id", Value::make_text("0"));
		clip0.set("length", Value::make_text("96"));
		clips.append(std::move(clip0));
		Value clip1 = Value::make_map();
		clip1.set("id", Value::make_text("1"));
		clip1.set("length", Value::make_text("192"));
		clips.append(std::move(clip1));
		song.set("clips", std::move(clips));

		ValueTreeDeserializer d{song};
		d.match('{'); // position at the map, exactly as readFromFile would
		Value rebuilt = buildValue(d);

		expect(rebuilt.find("name")->str()).to_equal(std::string("Track"));
		const Value* rebuiltClips = rebuilt.find("clips");
		expect(rebuiltClips->is_array()).to_be_true();
		expect(rebuiltClips->items().size()).to_equal(static_cast<std::size_t>(2));

		const Value& e0 = rebuiltClips->items()[0];
		expect(e0.is_map()).to_be_true();
		expect(e0.find("id")->str()).to_equal(std::string("0"));
		expect(e0.find("length")->str()).to_equal(std::string("96"));

		const Value& e1 = rebuiltClips->items()[1];
		expect(e1.is_map()).to_be_true();
		expect(e1.find("id")->str()).to_equal(std::string("1"));
		expect(e1.find("length")->str()).to_equal(std::string("192"));

		// Whole-tree structural check: keys in order at the top level too.
		expect(rebuilt.entries()[0].first).to_equal(std::string("name"));
		expect(rebuilt.entries()[1].first).to_equal(std::string("clips"));
	});
});

CPPSPEC_SPEC(build_value);
