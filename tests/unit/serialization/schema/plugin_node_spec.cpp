/*
 * Copyright © 2026 Synthstrom Audible Limited
 *
 * This file is part of The Synthstrom Audible Deluge Firmware.
 *
 * The Synthstrom Audible Deluge Firmware is free software: you can redistribute it and/or modify it under the
 * terms of the GNU General Public License as published by the Free Software Foundation,
 * either version 3 of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY;
 * without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along with this program.
 * If not, see <https://www.gnu.org/licenses/>.
 */

#include "allocation_count.h"
#include "serialization/schema/plugin_node.h"

#include "serialization/parse_json.h"
#include "serialization/schema/descriptor.h"
#include "serialization/schema/reader.h"
#include "serialization/schema/report.h"
#include "serialization/schema/value_reader.h"
#include "serialization/schema/value_writer.h"
#include "serialization/schema/walk_context.h"
#include "serialization/schema/writer.h"
import deluge.serialization.value;
#include "support/printers/schema_report_printer.h"
#include "support/printers/value_printer.h"

#include <cstddef>
#include <cstdint>
#include <expected>
#include <limits>
#include <optional>
#include <string_view>
#include <utility>
#include <vector>

#include <cppspec.hpp>

using deluge::serialization::test::allocations;

namespace {

using namespace deluge::serialization::schema;
using deluge::serialization::parse_json;
using deluge::serialization::Value;

Value json(std::string_view text) {
	return *parse_json(text);
}

/// What a test plugin's entries hold: two numbers, and the tick magnitude they were read at.
struct Entries {
	int64_t x{0};
	int64_t y{0};
	int32_t tick_magnitude{-1};
	bool operator==(const Entries&) const = default;
};

/// Reads `{"x": n, "y": n}` into @p into.
std::expected<void, LoadError> read_entries(Entries& into, Reader& in, int32_t tick_magnitude, WalkContext& walk) {
	into.tick_magnitude = tick_magnitude;
	in.enter_record();
	while (const std::optional<std::string_view> key = in.next_key()) {
		walk.enter(*key);
		const std::optional<int64_t> number = in.integer();
		if (!number) {
			return std::unexpected(walk.error(LoadError::Kind::WrongType));
		}
		(*key == "x" ? into.x : into.y) = *number;
		walk.leave();
	}
	return {};
}

/// What reading @p node as a version-2 node gave.
struct Read {
	std::expected<PluginOutcome, LoadError> outcome;
	Entries entries;
	std::vector<LoadNote> notes;
};

Read read_node(const Value& node, std::string_view at = {}) {
	WalkContext walk;
	if (!at.empty()) {
		walk.enter(at);
	}
	ValueReader in{node};
	Entries entries;
	auto outcome = read_plugin_node(
	    in, 2,
	    [&](Reader& reader, int32_t tick_magnitude) { return read_entries(entries, reader, tick_magnitude, walk); },
	    walk);
	return {.outcome = std::move(outcome), .entries = entries, .notes = std::move(walk).take_report().notes};
}

/// The allocations reading @p node in stream makes, on a walk that has already been as deep as its entries' keys.
std::size_t allocations_to_read(const Value& node) {
	WalkContext walk;
	walk.enter(kEntriesKey);
	walk.enter("x");
	walk.leave();
	walk.leave();
	ValueReader in{node};
	Entries entries;
	const std::size_t before = allocations();
	const auto outcome = read_plugin_node(
	    in, 2,
	    [&](Reader& reader, int32_t tick_magnitude) { return read_entries(entries, reader, tick_magnitude, walk); },
	    walk);
	const std::size_t made = allocations() - before;
	return outcome.has_value() ? made : std::numeric_limits<std::size_t>::max();
}

} // namespace

// clang-format off
describe plugin_node("a plugin node in stream", ${
	it("writes its entries through a callback", _ {
		ValueWriter out;
		write_plugin_node(out, 2, 3, [](Writer& entries) {
			entries.begin_record();
			entries.key("x");
			entries.integer(4);
			entries.key("y");
			entries.integer(5);
			entries.end_record();
		});
		expect(std::move(out).take()).to_equal(json(R"({"version": 2, "tickMagnitude": 3, "entries": {"x": 4, "y": 5}})"));
	});

	it("reads its entries in stream at the tick magnitude it holds", _ {
		const Read read = read_node(json(R"({"version": 2, "tickMagnitude": 3, "entries": {"x": 4, "y": 5}})"));
		expect(read.outcome).to_equal(std::expected<PluginOutcome, LoadError>{PluginDecoded{}});
		expect(read.entries).to_equal(Entries{.x = 4, .y = 5, .tick_magnitude = 3});
		expect(read.notes).to_equal(std::vector<LoadNote>{});
	});

	it("reads entries that come before its version and tick magnitude the same", _ {
		const Read read = read_node(json(R"({"entries": {"x": 4, "y": 5}, "tickMagnitude": 3, "version": 2})"));
		expect(read.outcome).to_equal(std::expected<PluginOutcome, LoadError>{PluginDecoded{}});
		expect(read.entries).to_equal(Entries{.x = 4, .y = 5, .tick_magnitude = 3});
	});

	it("allocates nothing of its own to read a node in writing order", _ {
		const Value empty = json("{}");
		ValueReader frames{empty};
		const std::size_t before = allocations();
		frames.enter_record();
		const std::size_t reader_frames = allocations() - before; // the reader's frame stack, made once
		expect(allocations_to_read(json(R"({"version": 2, "tickMagnitude": 3, "entries": {"x": 4, "y": 5}})")))
		    .to_equal(reader_frames);
	});

	it("keeps a node of another version whole, for the walk to note as such", _ {
		const Value node = json(R"({"version": 1, "tickMagnitude": 0, "entries": {"x": 4}, "w": true})");
		const Read read = read_node(node);
		expect(read.outcome).to_equal(std::expected<PluginOutcome, LoadError>{
		    PluginKept{.node = node, .why = LoadNote::Kind::PluginVersionDiffers}});
		expect(read.entries).to_equal(Entries{});
		expect(read.notes).to_equal(std::vector<LoadNote>{});
	});

	it("keeps a node of another version in the document's order of keys", _ {
		for (const std::string_view text : {R"({"entries": {"x": 4}, "tickMagnitude": 0, "w": true, "version": 1})",
		                                     R"({"tickMagnitude": 0, "version": 1, "entries": {"x": 4}})"}) {
			const Value node = json(text);
			expect(read_node(node).outcome)
			    .to_equal(std::expected<PluginOutcome, LoadError>{
			        PluginKept{.node = node, .why = LoadNote::Kind::PluginVersionDiffers}});
		}
	});

	it("drops a key it does not know from a node it reads, noting it", _ {
		const Read read = read_node(json(R"({"w": 1, "version": 2, "tickMagnitude": 0, "entries": {"x": 4}})"));
		expect(read.outcome).to_equal(std::expected<PluginOutcome, LoadError>{PluginDecoded{}});
		expect(read.notes).to_equal(std::vector<LoadNote>{{LoadNote::Kind::UnknownKeyDropped, "w"}});
	});

	it("refuses a node without a tick magnitude", _ {
		const Read read = read_node(json(R"({"version": 2, "entries": {"x": 4}})"), "node");
		expect(read.outcome).to_equal(std::expected<PluginOutcome, LoadError>{
		    std::unexpected(LoadError{LoadError::Kind::BadPluginState, "node"})});
	});

	it("refuses a node that is not a record, or whose entries are not one", _ {
		expect(read_node(json("4"), "node").outcome).to_equal(std::expected<PluginOutcome, LoadError>{
		    std::unexpected(LoadError{LoadError::Kind::BadPluginState, "node"})});
		expect(read_node(json(R"({"version": 2, "tickMagnitude": 0, "entries": 4})"), "node").outcome)
		    .to_equal(std::expected<PluginOutcome, LoadError>{
		        std::unexpected(LoadError{LoadError::Kind::BadPluginState, "node"})});
	});

	it("reads a tree's version and tick magnitude as decimal text, text that does not parse as 0", _ {
		const Value node = json(R"({"version": "2", "tickMagnitude": "three", "entries": {"x": 4}})");
		const std::optional<PluginNode> read = read_plugin_node(node);
		expect(read.transform(&PluginNode::version)).to_equal(std::optional<uint32_t>{2});
		expect(read.transform(&PluginNode::tick_magnitude)).to_equal(std::optional<int32_t>{0});
		expect(read_plugin_node(json(R"({"version": 2, "tickMagnitude": [3], "entries": {"x": 4}})")))
		    .not_().to_have_value();
		expect(read_plugin_node(json(R"({"tickMagnitude": 3, "entries": {"x": 4}})"))).not_().to_have_value();
	});

	it("passes on an error in its entries, at its path", _ {
		const Read read = read_node(json(R"({"version": 2, "tickMagnitude": 0, "entries": {"x": "four"}})"), "node");
		expect(read.outcome).to_equal(std::expected<PluginOutcome, LoadError>{
		    std::unexpected(LoadError{LoadError::Kind::WrongType, "node/entries/x"})});
	});
});
// clang-format on

CPPSPEC_SPEC(plugin_node);
