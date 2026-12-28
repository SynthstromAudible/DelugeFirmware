#include "allocation_count.h"
#include "serialization/parse_json.h"
#include "serialization/schema/json_reader.h"
#include "serialization/schema/reader.h"
#include "serialization/schema/report.h"
#include "serialization/schema/value_reader.h"
import deluge.serialization.value;
#include "serialization/write_json.h"
#include "support/printers/optional_printer.h"
#include "support/printers/parse_error_printer.h"
#include "support/schema/generator.h"
#include "test_schemas.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <format>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "support/spec_main.h"
#include <cppspec.hpp>

using deluge::serialization::parse_json;
using deluge::serialization::ParseError;
using deluge::serialization::TextSource;
using deluge::serialization::Value;
using deluge::serialization::write_json;
using deluge::serialization::test::allocations;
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

/// Malformed texts, and where each stops being JSON.
const std::vector<std::pair<std::string_view, ParseError>>& malformed() {
	static const std::vector<std::pair<std::string_view, ParseError>> kMalformed{
	    {R"({"a":1)", {1, 7}},     {R"({"a" 1})", {1, 6}}, {"[1,]", {1, 4}},
	    {R"({"a":01})", {1, 7}},   {"\"\x01\"", {1, 2}},   {R"("\q")", {1, 3}},
	    {R"("\ud800")", {1, 8}},   {"tru", {1, 4}},        {"{} x", {1, 4}},
	    {"{\n\"a\":\n}", {3, 1}},  {"", {1, 1}},           {R"({"a":1,})", {1, 8}},
	    {R"(["\udc00"])", {1, 9}}, {"-", {1, 2}},          {"1.", {1, 3}},
	};
	return kMalformed;
}

/// A record of @p count keys, each 30 characters, every value 1.
std::string record_of(std::size_t count) {
	std::string text = "{";
	for (std::size_t key = 0; key < count; ++key) {
		text += std::format(R"({}"{:030}": 1)", key == 0 ? "" : ",", key);
	}
	return text + "}";
}

/// A list of @p count records like those a song's lists hold.
std::string list_of(std::size_t count) {
	std::string text = "[";
	for (std::size_t item = 0; item < count; ++item) {
		text += std::format(R"({}{{"id": {}, "name": "track {}", "on": true}})", item == 0 ? "" : ",", item, item);
	}
	return text + "]";
}
/// A source that hands out @p text, then fails: a card read that errors partway.
class FailingSource final : public deluge::serialization::Source {
public:
	explicit FailingSource(std::string_view text) : text_{text} {}
	[[nodiscard]] std::string_view next() override { return std::exchange(text_, std::string_view{}); }
	[[nodiscard]] bool failed() const override { return text_.empty(); }

private:
	std::string_view text_;
};

/// Allocations a JsonReader makes reading @p depth nested lists around one integer.
std::size_t nested_allocations(std::size_t depth) {
	const std::string text = std::string(depth, '[') + "1" + std::string(depth, ']');
	TextSource source{text};
	const std::size_t before = allocations();
	JsonReader in{source};
	std::string out;
	dump(in, out);
	return allocations() - before;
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

	it("reads a subtree as parse_json reads it", _ {
		for (uint32_t seed = 1; seed <= 200; ++seed) {
			const std::string text = write_json(Generator{seed, {.unknown_keys = true, .plugin_nodes = true}}.record(kPanelDesc));
			for (const std::size_t chunk : kChunks) {
				TextSource source{text, chunk};
				JsonReader in{source};
				expect(in.value()).to_equal(*parse_json(text));
				expect(in.done()).to_equal(true);
			}
		}
	});

	it("reports where malformed text stops being JSON", _ {
		for (const auto& [text, where] : malformed()) {
			for (const std::size_t chunk : kChunks) {
				TextSource source{text, chunk};
				JsonReader in{source};
				std::string out;
				dump(in, out);
				expect(in.done()).to_equal(false);
				expect(in.error()).to_equal(std::optional<ParseError>{where});
			}
		}
	});

	it("is done only after the whole document and trailing whitespace", _ {
		for (const std::size_t chunk : kChunks) {
			TextSource whole{"{\"a\":1}\n\t ", chunk};
			JsonReader in{whole};
			(void)in.value();
			expect(in.done()).to_equal(true);
			expect(in.error()).to_equal(std::optional<ParseError>{});

			TextSource trailing{R"({"a":1} {})", chunk};
			JsonReader again{trailing};
			(void)again.value();
			expect(again.done()).to_equal(false);
			expect(again.error()).to_equal(std::optional<ParseError>{ParseError{1, 9}});

			TextSource part{R"({"a":1})", chunk};
			JsonReader unread{part};
			unread.enter_record();
			expect(unread.done()).to_equal(false);
		}
	});

	it("reads a document 64 deep, past its reserved depth", _ {
		const std::string text = std::string(64, '[') + "1" + std::string(64, ']');
		for (const std::size_t chunk : kChunks) {
			expect(stream_dump(text, chunk)).to_equal(tree_dump(text));
		}
	});

	it("allocates no more for many keys than for two", _ {
		const auto walked = [](const std::string& text) {
			TextSource source{text};
			const std::size_t before = allocations();
			JsonReader in{source};
			in.enter_record();
			while (in.next_key()) {
				(void)in.integer();
			}
			return allocations() - before;
		};
		expect(walked(record_of(40))).to_equal(walked(record_of(2)));
	});

	it("holds no more for a long list than a short one", _ {
		const auto peak = [](const std::string& text) {
			TextSource source{text, 7};
			JsonReader in{source};
			std::string out;
			dump(in, out);
			return in.peak_bytes();
		};
		expect(peak(list_of(1000))).to_equal(peak(list_of(10)));
		expect(peak(list_of(10))).not_().to_equal(std::size_t{0});
	});
	it("reads \\u escapes and a surrogate pair in a key and a text split at every byte the same as whole", _ {
		const std::string_view text = R"({"k\ud83d\ude00\u00e9": "a\ud83d\ude00\u00e9\u20ac"})";
		const std::string whole = stream_dump(text, 4096);
		expect(whole).to_equal(std::string{"{\"k\U0001F600\u00e9\":t\"a\U0001F600\u00e9\u20ac\",},"});
		for (std::size_t chunk = 1; chunk <= 16; ++chunk) {
			expect(stream_dump(text, chunk)).to_equal(whole);
		}
	});

	it("keeps lines and columns across runs of whitespace and digits split at every byte", _ {
		const std::string_view text = "{\n\t\"a\": 12345,\n\t\t\"b\": 67890\n\t\"c\"}";
		for (std::size_t chunk = 1; chunk <= 16; ++chunk) {
			TextSource source{text, chunk};
			JsonReader in{source};
			std::string out;
			dump(in, out);
			expect(in.error()).to_equal(std::optional<ParseError>{ParseError{4, 2}});
		}
	});

	it("reports a source that fails as malformed text, at where it stopped", _ {
		FailingSource cut{R"({"a": [1, 2)"};
		JsonReader in{cut};
		std::string out;
		dump(in, out);
		expect(in.done()).to_equal(false);
		expect(in.error()).to_equal(std::optional<ParseError>{ParseError{1, 12}});

		FailingSource after{R"({"a": 1})"};
		JsonReader read{after};
		(void)read.value();
		expect(read.done()).to_equal(false);
	});

	it("reads 64 deep with at most four allocations more than 16 deep", _ {
		expect(nested_allocations(64)).to_be_less_than(nested_allocations(16) + 5);
	});
});
// clang-format on

DELUGE_SPEC(json_reader_spec, json_reader)
