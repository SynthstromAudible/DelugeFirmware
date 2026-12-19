#include "serialization/parse_json.h"
#include "serialization/schema/json_reader.h"
#include "serialization/schema/reader.h"
#include "serialization/schema/value_reader.h"
#include "serialization/source.h"
#include "serialization/value.h"
#include "serialization/write_json.h"
#include "support/schema/generator.h"
#include "test_schemas.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <format>
#include <optional>
#include <string>
#include <string_view>

#include "support/spec_main.h"
#include <cppspec.hpp>

using deluge::serialization::parse_json;
using deluge::serialization::TextSource;
using deluge::serialization::Value;
using deluge::serialization::write_json;
using namespace deluge::serialization::schema;
using namespace deluge::serialization::schema::test;

namespace {
/// The chunk sizes every case reads at: a byte at a time, a few bytes, and a whole small document.
constexpr std::array<std::size_t, 3> kChunks{1, 7, 4096};

/// Every token @p in reads, in order, as text: records and lists by their brackets, keys and scalars by their text.
void dump(Reader& in, std::string& out) {
	switch (in.peek()) {
	case Token::Record:
		out += '{';
		in.enter_record();
		while (const auto key = in.next_key()) {
			out += std::format("\"{}\":", *key);
			dump(in, out);
		}
		out += '}';
		break;
	case Token::List:
		out += '[';
		in.enter_list();
		while (in.next_item()) {
			dump(in, out);
		}
		out += ']';
		break;
	case Token::Integer: {
		const auto number = in.integer();
		out += number ? std::format("i{}", *number) : std::string{"i?"};
		break;
	}
	case Token::Real:
		out += std::format("r{}", in.real().value_or(-1.5));
		break;
	case Token::Boolean:
		out += in.boolean().value_or(false) ? "true" : "false";
		break;
	case Token::Text:
		out += std::format("t\"{}\"", in.text().value_or("?"));
		break;
	case Token::None:
		(void)in.value();
		out += "null";
		break;
	case Token::End:
		out += "END";
		break;
	}
	out += ',';
}

/// The token dump of @p text through the tree: parse_json, then a ValueReader.
std::string tree_dump(std::string_view text) {
	const auto tree = parse_json(text);
	if (!tree) {
		return "unparsed";
	}
	ValueReader in{*tree};
	std::string out;
	dump(in, out);
	return out;
}

/// The token dump of @p text through a JsonReader reading chunks of @p chunk bytes.
std::string stream_dump(std::string_view text, std::size_t chunk) {
	TextSource source{text, chunk};
	JsonReader in{source};
	std::string out;
	dump(in, out);
	return out;
}
} // namespace

// clang-format off
describe json_reader("the streaming JSON reader", ${
	it("reads every token a ValueReader reads, in order", _ {
		for (uint32_t seed = 1; seed <= 200; ++seed) {
			const Value document = Generator{seed, {.unknown_keys = true, .out_of_range = true, .plugin_nodes = true}}
			                           .record(kPanelDesc);
			const std::string text = write_json(document);
			for (const std::size_t chunk : kChunks) {
				expect(stream_dump(text, chunk)).to_equal(tree_dump(text));
			}
		}
	});

	it("reads a key and a text longer than a chunk", _ {
		const std::string text = std::format(R"({{"{}": "{}"}})", std::string(300, 'k'), std::string(5000, 'v'));
		for (const std::size_t chunk : kChunks) {
			expect(stream_dump(text, chunk)).to_equal(tree_dump(text));
		}
	});

	it("reads UTF-8 and a surrogate pair split across chunks the same as whole", _ {
		const std::string_view text = R"("é€😀é😀")";
		for (const std::size_t chunk : kChunks) {
			TextSource source{text, chunk};
			JsonReader in{source};
			expect(in.text()).to_equal(std::optional<std::string>{"é€😀é😀"});
		}
	});

	it("reads a number at the very end of the document", _ {
		for (const std::size_t chunk : kChunks) {
			expect(stream_dump(R"({"a":12})", chunk)).to_equal(std::string{R"({"a":i12,},)"});
			expect(stream_dump("42", chunk)).to_equal(std::string{"i42,"});
			expect(stream_dump("-0.5e+2", chunk)).to_equal(std::string{"r-50,"});
			expect(stream_dump("[true,false,null]", chunk)).to_equal(std::string{"[true,false,null,],"});
		}
	});

	it("keeps each enclosing record's key while a nested one is read", _ {
		for (const std::size_t chunk : kChunks) {
			TextSource source{R"({"outer": {"inner": {"deeper": 1, "other": [2]}, "next": 3}})", chunk};
			JsonReader in{source};
			in.enter_record();
			const auto outer = in.next_key();
			in.enter_record();
			const auto inner = in.next_key();
			in.enter_record();
			while (const auto key = in.next_key()) {
				(void)in.value();
			}
			expect(std::string{inner.value_or("")}).to_equal(std::string{"inner"});
			const auto next = in.next_key();
			expect(std::string{next.value_or("")}).to_equal(std::string{"next"});
			expect(in.integer()).to_equal(std::optional<int64_t>{3});
			expect(std::string{outer.value_or("")}).to_equal(std::string{"outer"});
		}
	});

	it("reads an integer past int64 as no integer, but as a real", _ {
		for (const std::size_t chunk : kChunks) {
			TextSource whole{"[9223372036854775808, 9223372036854775808]", chunk};
			JsonReader in{whole};
			in.enter_list();
			(void)in.next_item();
			expect(in.peek()).to_equal(Token::Integer);
			expect(in.integer()).to_equal(std::optional<int64_t>{});
			(void)in.next_item();
			expect(in.real()).to_equal(std::optional<double>{9223372036854775808.0});
		}
	});

	it("skips a value the walk steps past without reading", _ {
		for (const std::size_t chunk : kChunks) {
			TextSource source{R"({"skipped": {"a": [1, {"b": "c"}]}, "read": 5})", chunk};
			JsonReader in{source};
			in.enter_record();
			expect(in.next_key()).to_equal(std::optional<std::string_view>{"skipped"});
			expect(in.next_key()).to_equal(std::optional<std::string_view>{"read"});
			expect(in.integer()).to_equal(std::optional<int64_t>{5});
			expect(in.next_key()).to_equal(std::optional<std::string_view>{});
		}
	});
});
// clang-format on

DELUGE_SPEC(json_reader_spec, json_reader)
