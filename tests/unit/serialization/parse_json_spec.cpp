#include "schema/test_schemas.h"
#include "serialization/parse_json.h"
#include "serialization/schema/report.h"
import deluge.serialization.value;
#include "serialization/write_json.h"
#include "support/json_reference_parser.h"
#include "support/printers/optional_printer.h"
#include "support/printers/parse_error_printer.h"
#include "support/schema/generator.h"
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "support/test_paths.h"

#include <cppspec.hpp>

namespace {
/// Every committed JSON fixture's text, under tests/golden and tests/unit.
std::vector<std::string> fixtures() {
	std::vector<std::string> texts;
	for (const std::filesystem::path& root :
	     {deluge::test::tests_root() / "golden", deluge::test::tests_root() / "unit"}) {
		for (const auto& entry : std::filesystem::recursive_directory_iterator{root}) {
			if (entry.is_regular_file() && entry.path().extension() == ".json") {
				std::ifstream file{entry.path(), std::ios::binary};
				texts.emplace_back(std::istreambuf_iterator<char>{file}, std::istreambuf_iterator<char>{});
			}
		}
	}
	return texts;
}

/// Whether parse_json and the old parser agree on @p text: both refuse it, or both build one tree.
bool agrees(std::string_view text) {
	const auto now = deluge::serialization::parse_json(text);
	const auto before = deluge::serialization::test::parse_json_reference(text);
	if (now.has_value() != before.has_value()) {
		return false;
	}
	return !now || *now == *before;
}

const std::vector<std::pair<std::string_view, deluge::serialization::ParseError>>& malformed() {
	static const std::vector<std::pair<std::string_view, deluge::serialization::ParseError>> kMalformed{
	    {R"({"a":1)", {1, 7}}, {R"({"a" 1})", {1, 6}},   {"[1,]", {1, 4}},        {R"({"a":01})", {1, 7}},
	    {"\"\x01\"", {1, 2}},  {R"("\q")", {1, 3}},      {R"("\ud800")", {1, 8}}, {"tru", {1, 4}},
	    {"{} x", {1, 4}},      {"{\n\"a\":\n}", {3, 1}},
	};
	return kMalformed;
}
} // namespace

// clang-format off
describe parse_json("deluge::serialization::parse_json", ${
	using deluge::serialization::parse_json;
	it("parses an object with ordered scalar members", _{
		// Keys are given in a NON-alphabetical order so this case actually
		// disambiguates insertion order from a sorted map.
		auto v = parse_json(R"({"section":2,"id":7})");
		expect(v.has_value()).to_be_true();
		expect(v->is_map()).to_be_true();
		expect(v->entries()[0].first).to_equal(std::string("section")); // insertion order, not sorted
		expect(v->entries()[1].first).to_equal(std::string("id"));
		expect(v->find("id")->str()).to_equal(std::string("7"));        // raw token text
	});
	it("parses nested arrays and objects", _{
		auto v = parse_json(R"({"clips":[{"id":1},{"id":2}]})");
		expect(v.has_value()).to_be_true();
		const auto* clips = v->find("clips");
		expect(clips->is_array()).to_be_true();
		expect(clips->items().size()).to_equal(std::size_t{2});
		expect(clips->items()[1].find("id")->str()).to_equal(std::string("2"));
	});
	it("stores strings unquoted", _{
		auto v = parse_json(R"({"name":"kick"})");
		expect(v->find("name")->str()).to_equal(std::string("kick"));
	});
	it("unescapes strings", _{
		auto v = parse_json(R"({"name":"kick\n\"snare\"\\hat"})");
		expect(v.has_value()).to_be_true();
		expect(v->find("name")->str()).to_equal(std::string("kick\n\"snare\"\\hat"));
	});
	it("unescapes a BMP \\uXXXX escape", _{
		auto v = parse_json(R"({"c":"\u0041"})"); // U+0041 LATIN CAPITAL LETTER A
		expect(v.has_value()).to_be_true();
		expect(v->find("c")->str()).to_equal(std::string("A"));
	});
	it("decodes a \\u surrogate pair to UTF-8", _{
		// Escaped UTF-16 surrogate pair for U+1F600 GRINNING FACE; this
		// exercises the surrogate-combining + UTF-8 encoding path specifically.
		auto v = parse_json(R"({"e":"\uD83D\uDE00"})");
		expect(v.has_value()).to_be_true();
		expect(v->find("e")->str()).to_equal(std::string("\U0001F600")); // 4 UTF-8 bytes
	});
	it("returns nullopt on a lone high surrogate", _{
		expect(parse_json(R"({"c":"\uD83D"})").has_value()).to_be_false();
	});
	it("returns nullopt on invalid \\u hex digits", _{
		expect(parse_json(R"({"c":"\uZZZZ"})").has_value()).to_be_false();
	});
	it("returns nullopt on malformed input", _{
		expect(parse_json(R"({"id":)").has_value()).to_be_false();
	});
	it("returns nullopt on trailing garbage", _{
		expect(parse_json(R"({"id":7} garbage)").has_value()).to_be_false();
	});
	it("returns nullopt on missing comma", _{
		expect(parse_json(R"({"id":7 "section":2})").has_value()).to_be_false();
	});
	it("parses top-level scalars", _{
		auto v = parse_json("true");
		expect(v.has_value()).to_be_true();
		expect(v->is_scalar()).to_be_true();
		expect(v->str()).to_equal(std::string("true"));
	});
	it("parses an empty object and empty array", _{
		auto obj = parse_json("{}");
		expect(obj.has_value()).to_be_true();
		expect(obj->is_map()).to_be_true();
		expect(obj->entries().size()).to_equal(std::size_t{0});

		auto arr = parse_json("[]");
		expect(arr.has_value()).to_be_true();
		expect(arr->is_array()).to_be_true();
		expect(arr->items().size()).to_equal(std::size_t{0});
	});
	it("keeps whether a scalar was a number, text or a literal", _{
		auto v = parse_json(R"({"n": 96, "t": "96", "l": true})");
		expect(v->find("n")->is_number()).to_be_true();
		expect(v->find("t")->is_text()).to_be_true();
		expect(v->find("l")->is_bool()).to_be_true();
		expect(v->find("n")->str()).to_equal(std::string("96"));
	});
	it("reads each scalar as its type, a number keeping its text", _{
		auto v = parse_json(R"({"a":1.50,"b":true,"c":null,"d":"x"})");
		expect(v->find("a")->str()).to_equal(std::string("1.50"));
		expect(v->find("a")->as_real()).to_equal(std::optional{1.5});
		expect(v->find("b")->as_bool()).to_equal(std::optional{true});
		expect(v->find("c")->is_null()).to_be_true();
		expect(v->find("d")->is_text()).to_be_true();
	});
	it("builds the tree the reference parser builds", _{
		const auto texts = fixtures();
		expect(texts.empty()).to_equal(false);
		for (const std::string& text : texts) {
			expect(agrees(text)).to_equal(true);
		}
		using namespace deluge::serialization::schema::test;
		for (uint32_t seed = 1; seed <= 500; ++seed) {
			expect(agrees(deluge::serialization::write_json(
			    Generator{seed, {.unknown_keys = true, .out_of_range = true, .plugin_nodes = true}}.record(kPanelDesc))))
			    .to_equal(true);
		}
		for (const auto& [text, where] : malformed()) {
			expect(agrees(text)).to_equal(true);
		}
	});

	it("reports where it stops, as JsonReader does", _{
		for (const auto& [text, where] : malformed()) {
			const auto parsed = parse_json(text);
			expect(parsed.has_value()).to_equal(false);
			if (!parsed) {
				expect(parsed.error()).to_equal(where);
			}
		}
	});
});

CPPSPEC_SPEC(parse_json);
