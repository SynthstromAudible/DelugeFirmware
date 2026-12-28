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

#include "effects/schema/chain_node.h"

#include "effect_test_states.h"
#include "effects/chain.h"
#include "effects/state.h"
#include "plugin/plugin.h"
#include "plugin/types/sync.h"
#include "serialization/schema/report.h"
#include "serialization/schema/value_reader.h"
#include "serialization/schema/value_writer.h"
#include "serialization/schema/walk_context.h"
import deluge.serialization.value;
#include "support/printers/chain_view_printer.h"
#include "support/printers/effect_sections_printer.h"
#include "support/printers/schema_report_printer.h"
#include "support/printers/value_printer.h"

#include <cstdint>
#include <expected>
#include <ostream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <cppspec.hpp>

namespace {

namespace sch = deluge::serialization::schema;
using deluge::effects::ChainNode;
using deluge::effects::ChainView;
using deluge::effects::testing::busy;
using deluge::plugin::CodecContext;
using deluge::plugin::SyncLevel;
using deluge::serialization::Value;

Value written(const ChainNode& node, int32_t tick_magnitude) {
	sch::ValueWriter out;
	deluge::effects::schema::write_chain_node(node, out, CodecContext{.input_tick_magnitude = tick_magnitude});
	return std::move(out).take();
}

std::expected<ChainNode, sch::LoadError> read_back(const Value& entries, ChainNode onto, int32_t tick_magnitude) {
	sch::WalkContext walk;
	sch::ValueReader in{entries};
	return deluge::effects::schema::read_chain_node(in, std::move(onto),
	                                                CodecContext{.input_tick_magnitude = tick_magnitude}, walk);
}

/// The value at @p path (keys joined by `/`) in @p root.
Value at(const Value& root, std::string_view path) {
	const Value* value = &root;
	while (!path.empty() && value != nullptr) {
		const std::size_t slash = path.find('/');
		value = value->find(path.substr(0, slash));
		path = slash == std::string_view::npos ? std::string_view{} : path.substr(slash + 1);
	}
	return value != nullptr ? *value : Value::make_null();
}

std::vector<std::string> keys(const Value& map) {
	std::vector<std::string> found;
	for (const auto& [key, value] : map.entries()) {
		found.push_back(key);
	}
	return found;
}

ChainNode busy_node() {
	return {.states = busy(), .view = ChainView{.mod_fx_param = 2, .filter_type = 1}};
}

} // namespace

namespace deluge::effects {
/// A chain node, printed part by part.
inline std::ostream& operator<<(std::ostream& out, const ChainNode& node) {
	const EffectStates& s = node.states;
	return out << "{" << s.filter << " " << s.saturation << " " << s.mod_fx << " " << s.delay << " " << s.stutter << " "
	           << s.compressor << " " << s.sidechain << " " << node.view << "}";
}
} // namespace deluge::effects

// clang-format off
describe chain_node("an effect chain's node, by schema", ${
	it("reads back what it writes at tick magnitudes 1 and 3", _ {
		for (const int32_t tick : {1, 3}) {
			const auto read = read_back(written(busy_node(), tick), ChainNode{}, tick);
			expect(read).to_have_value();
			expect(*read).to_equal(busy_node());
		}
	});

	it("writes a compressor knob as its raw word", _ {
		expect(at(written(busy_node(), 1), "effects/audioCompressor/attack")).to_equal(Value::make_integer(1 << 24));
	});

	it("writes the delay's sync level relative to the song's tick magnitude", _ {
		ChainNode node = busy_node();
		node.states.delay.sync_level = SyncLevel::Sixteenth;
		expect(at(written(node, 1), "effects/delay/syncLevel")).to_equal(Value::make_integer(5));
		expect(at(written(node, 3), "effects/delay/syncLevel")).to_equal(Value::make_integer(7));
	});

	it("writes every effect's key for a default chain", _ {
		expect(keys(at(written(ChainNode{}, 1), "effects")))
		    .to_equal(std::vector<std::string>{"modFXType", "lpfMode", "hpfMode", "filterRoute", "clippingAmount", "delay",
		                                       "sidechain", "audioCompressor", "stutter"});
	});

	it("keeps what it reads onto where the node is silent", _ {
		const auto read = read_back(Value::make_map(), busy_node(), 1);
		expect(read).to_have_value();
		expect(*read).to_equal(busy_node());
	});
});
// clang-format on

CPPSPEC_SPEC(chain_node);
