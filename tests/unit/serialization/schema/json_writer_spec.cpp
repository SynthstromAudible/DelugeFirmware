#include "serialization/schema/json_writer.h"
#include "serialization/schema/traversal.h"
#include "serialization/schema/value_codec.h"
#include "serialization/schema/value_writer.h"
#include "serialization/schema/walk_context.h"
#include "serialization/schema/writer.h"
#include "serialization/sink.h"
#include "serialization/value.h"
#include "serialization/write_json.h"
#include "support/schema/generator.h"
#include "test_schemas.h"

#include <cstdint>
#include <limits>
#include <string>
#include <utility>

#include "support/spec_main.h"
#include <cppspec.hpp>

using deluge::serialization::StringSink;
using deluge::serialization::Value;
using deluge::serialization::write_json;
using namespace deluge::serialization::schema;
using namespace deluge::serialization::schema::test;

namespace {
/// What @p writes writes, through a JsonWriter.
template <typename Writes>
std::string streamed(Writes writes) {
	StringSink sink;
	{
		JsonWriter out{sink};
		writes(out);
	}
	return std::move(sink).take();
}

/// What @p writes writes, through the tree a ValueWriter builds and write_json.
template <typename Writes>
std::string through_tree(Writes writes) {
	ValueWriter out;
	writes(out);
	return write_json(std::move(out).take());
}
} // namespace

// clang-format off
describe json_writer("the streaming JSON writer", ${
	it("writes what write_json writes of the tree a ValueWriter builds from the same calls", _ {
		for (uint32_t seed = 1; seed <= 200; ++seed) {
			const Value document = Generator{seed, {.unknown_keys = true, .plugin_nodes = true}}.record(kPanelDesc);
			const auto loaded = decode(kPanelSchema, document);
			expect(loaded).to_have_value();
			if (!loaded) {
				return;
			}
			const auto writes = [&](Writer& out) { encode_record(kPanelDesc, &loaded->value, out, WalkContext{}); };
			expect(streamed(writes)).to_equal(through_tree(writes));
		}
	});

	it("writes an empty record and list as {} and []", _ {
		const auto writes = [](Writer& out) {
			out.begin_record();
			out.key("m"); out.begin_record(); out.end_record();
			out.key("a"); out.begin_list(); out.end_list();
			out.end_record();
		};
		expect(streamed(writes)).to_equal(std::string{"{\n\t\"m\": {},\n\t\"a\": []\n}\n"});
		expect(streamed(writes)).to_equal(through_tree(writes));
	});

	it("escapes control bytes and quotes as write_json does", _ {
		const auto writes = [](Writer& out) { out.text("a\"b\\c\n\x01\t\r\x1f" "é"); };
		expect(streamed(writes)).to_equal(write_json(Value::make_text("a\"b\\c\n\x01\t\r\x1f" "é")));
	});

	it("writes a non-finite real as null", _ {
		const auto writes = [](Writer& out) {
			out.begin_list();
			out.real(std::numeric_limits<double>::infinity());
			out.real(std::numeric_limits<float>::quiet_NaN());
			out.real(0.1F);
			out.real(0.1);
			out.integer(std::numeric_limits<int64_t>::min());
			out.boolean(false);
			out.null();
			out.end_list();
		};
		expect(streamed(writes)).to_equal(std::string{"[\n\tnull,\n\tnull,\n\t0.1,\n\t0.1,\n\t-9223372036854775808,\n\tfalse,\n\tnull\n]\n"});
		expect(streamed(writes)).to_equal(through_tree(writes));
	});

	it("ends the document with a newline once the root closes", _ {
		expect(streamed([](Writer& out) { out.integer(42); })).to_equal(std::string{"42\n"});
		expect(streamed([](Writer& out) { out.begin_record(); out.end_record(); })).to_equal(std::string{"{}\n"});
	});

	it("writes a kept subtree at the depth it is put", _ {
		Value subtree = Value::make_map();
		subtree.set("x", Value::make_number_text("1.50"));
		Value inner = Value::make_array();
		inner.append(Value::make_text("t"));
		inner.append(Value::make_map());
		subtree.set("list", std::move(inner));
		const auto writes = [&](Writer& out) {
			out.begin_record();
			out.key("outer");
			out.begin_record();
			out.key("kept"); out.value(subtree);
			out.key("after"); out.integer(1);
			out.end_record();
			out.end_record();
		};
		expect(streamed(writes)).to_equal(through_tree(writes));
	});
});
// clang-format on

DELUGE_SPEC(json_writer_spec, json_writer)
