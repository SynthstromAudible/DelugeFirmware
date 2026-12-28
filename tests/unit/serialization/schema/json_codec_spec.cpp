#include "serialization/parse_json.h"
#include "serialization/schema/json_codec.h"
#include "serialization/schema/report.h"
#include "serialization/schema/value_codec.h"
import deluge.serialization.value;
#include "serialization/write_json.h"
#include "support/printers/optional_printer.h"
#include "support/printers/parse_error_printer.h"
#include "support/printers/schema_report_printer.h"
#include "support/schema/generator.h"
#include "test_schemas.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <format>
#include <string>
#include <string_view>

#include "support/spec_main.h"
#include <cppspec.hpp>

using deluge::serialization::parse_json;
using deluge::serialization::ParseError;
using deluge::serialization::Value;
using deluge::serialization::write_json;
using namespace deluge::serialization::schema;
using namespace deluge::serialization::schema::test;

namespace {
constexpr std::array<std::size_t, 3> kChunks{1, 7, 4096};

using Outcome = std::expected<Loaded<Panel>, LoadError>;

/// The tree's decode of @p text: parse_json, then decode, Malformed where the text is not JSON.
Outcome tree_decode(std::string_view text) {
	const auto tree = parse_json(text);
	if (!tree) {
		return std::unexpected(LoadError{.kind = LoadError::Kind::Malformed, .path = "", .at = tree.error()});
	}
	return decode(kPanelSchema, *tree);
}

/// What @p outcome holds, as text: the record written back and every note, or the error.
std::string summary(const Outcome& outcome) {
	if (!outcome) {
		std::ostringstream text;
		text << outcome.error();
		return "error " + text.str();
	}
	std::ostringstream notes;
	notes << outcome->report;
	return write_json(encode(kPanelSchema, outcome->value)) + notes.str();
}
} // namespace

// clang-format off
describe json_codec("the walk on the streaming backend", ${
	it("encodes the bytes write_json writes of the tree encode builds", _ {
		for (uint32_t seed = 1; seed <= 100; ++seed) {
			const auto loaded = decode(kPanelSchema, Generator{seed, {.unknown_keys = true, .plugin_nodes = true}}.record(kPanelDesc));
			expect(loaded).to_have_value();
			if (!loaded) {
				return;
			}
			expect(encode_json(kPanelSchema, loaded->value)).to_equal(write_json(encode(kPanelSchema, loaded->value)));
		}
	});

	it("decodes the record and report the tree decode does, at chunks 1, 7 and 4096", _ {
		for (uint32_t seed = 1; seed <= 100; ++seed) {
			const std::string text = write_json(
			    Generator{seed, {.unknown_keys = true, .out_of_range = true, .plugin_nodes = true}}.record(kPanelDesc));
			for (const std::size_t chunk : kChunks) {
				expect(summary(decode_json(kPanelSchema, text, Panel{}, chunk))).to_equal(summary(tree_decode(text)));
			}
		}
	});

	it("reads a repeated key the same on both backends", _ {
		const std::string_view text = R"({"level": 1, "name": "a", "level": 2, "name": "b"})";
		for (const std::size_t chunk : kChunks) {
			expect(summary(decode_json(kPanelSchema, text, Panel{}, chunk))).to_equal(summary(tree_decode(text)));
		}
	});

	it("keeps an unknown key read on the stream, as the tree does", _ {
		const std::string_view text = R"({"zzUnknown": {"deep": [1, "two", {"three": null}]}, "level": 3})";
		for (const std::size_t chunk : kChunks) {
			const Outcome streamed = decode_json(kPanelSchema, text, Panel{}, chunk);
			expect(summary(streamed)).to_equal(summary(tree_decode(text)));
			expect(streamed).to_have_value();
			if (streamed) {
				expect(streamed->value.extras).to_equal(tree_decode(text)->value.extras);
			}
		}
	});

	it("reads a plugin node written before the record's other keys, on the stream", _ {
		const std::string text = std::format(R"({{"plugin": {}, "level": 4}})",
		                                     R"({"version": 1, "tickMagnitude": 0, "entries": {"v": 9}})");
		for (const std::size_t chunk : kChunks) {
			expect(summary(decode_json(kPanelSchema, text, Panel{}, chunk))).to_equal(summary(tree_decode(text)));
		}
	});

	it("reports malformed text as Malformed where it stops being JSON, on both backends", _ {
		const LoadError cut{.kind = LoadError::Kind::Malformed, .path = "", .at = ParseError{.line = 1, .column = 6}};
		for (const std::size_t chunk : kChunks) {
			const Outcome streamed = decode_json(kPanelSchema, R"({"a":)", Panel{}, chunk);
			expect(streamed).not_().to_have_value();
			if (!streamed) {
				expect(streamed.error()).to_equal(cut);
			}
			const Outcome refused = decode_json(kPanelSchema, R"({"level": "text", "name":)", Panel{}, chunk);
			expect(summary(refused)).to_equal(summary(tree_decode(R"({"level": "text", "name":)")));
			expect(refused).not_().to_have_value();
			if (!refused) {
				expect(refused.error().kind).to_equal(LoadError::Kind::Malformed);
			}
		}
		expect(summary(tree_decode(R"({"a":)"))).to_equal(summary(std::unexpected(cut)));
	});
});
// clang-format on

DELUGE_SPEC(json_codec_spec, json_codec)
