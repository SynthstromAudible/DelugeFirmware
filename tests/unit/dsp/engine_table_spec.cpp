/*
 * Copyright © 2014-2023 Synthstrom Audible Limited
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
import deluge.instruments.classic.audio.engines;
import deluge.instruments.classic.audio.engine_table;
#include "instruments/classic/words.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <variant>

import deluge.instruments.classic.audio.backend;

#include "support/spec_main.h"
#include <cppspec.hpp>

import deluge.instruments.classic.types;
import deluge.instruments.classic.state;

using namespace deluge::synth;
using namespace deluge::instruments::classic::audio::backend;
using namespace deluge::instruments::classic::audio::engine_table;
using namespace deluge::instruments::classic::audio::engines;
using namespace deluge::instruments::classic::types;
using namespace deluge::instruments::classic::state;
using deluge::instruments::classic::parse_synth_mode;
using deluge::instruments::classic::to_string;

namespace {

constexpr std::array kModes{SynthMode::Subtractive, SynthMode::Fm, SynthMode::Ringmod, SynthMode::Dx7};
/// A value no row names.
constexpr auto kUnnamedMode = static_cast<SynthMode>(200);

/// How many rows name @p mode.
int32_t rows_naming(SynthMode mode) {
	int32_t rows = 0;
	for_each_row<EngineRows>([&]<class Row>(Row) { rows += Row::kMode == mode ? 1 : 0; });
	return rows;
}

/// Two slots that differ from the defaults, so a copy shows.
DualSourceState a_dual() {
	return {.slots = {VaState{}, WavetableState{}}, .sync = true};
}

} // namespace

static_assert(std::is_same_v<EngineState, std::variant<SubtractiveState, RingModState, FmState, Dx7State>>,
              "the saved engine state is the rows' states, in today's order");

// clang-format off
describe engine_table_spec_body("the engine table", ${
	it("names every synth mode in exactly one row", _{
		for (const SynthMode mode : kModes) {
			expect(rows_naming(mode)).to_equal(int32_t{1});
		}
		expect(int32_t{std::tuple_size_v<EngineRows>}).to_equal(int32_t{kModes.size()});
	});

	it("reads a state's mode from its row", _{
		expect(mode_of(SubtractiveState{})).to_equal(SynthMode::Subtractive);
		expect(mode_of(RingModState{})).to_equal(SynthMode::Ringmod);
		expect(mode_of(FmState{})).to_equal(SynthMode::Fm);
		expect(mode_of(Dx7State{})).to_equal(SynthMode::Dx7);
	});

	it("plays the oscillator slots in subtractive and ring-mod only", _{
		expect(holds_oscillators(SynthMode::Subtractive)).to_equal(true);
		expect(holds_oscillators(SynthMode::Ringmod)).to_equal(true);
		expect(holds_oscillators(SynthMode::Fm)).to_equal(false);
		expect(holds_oscillators(SynthMode::Dx7)).to_equal(false);
		expect(holds_oscillators(kUnnamedMode)).to_equal(false);
	});

	it("finds the oscillators of a state that holds them, and none in FM or DX7", _{
		EngineState sub{SubtractiveState{.oscillators = a_dual()}};
		expect(oscillators_of(sub) == &std::get<SubtractiveState>(sub).oscillators).to_equal(true);
		EngineState ring{RingModState{.oscillators = a_dual()}};
		expect(oscillators_of(ring) == &std::get<RingModState>(ring).oscillators).to_equal(true);
		const EngineState& const_ring = ring;
		expect(oscillators_of(const_ring) == &std::get<RingModState>(ring).oscillators).to_equal(true);
		EngineState fm{FmState{}};
		expect(oscillators_of(fm) == nullptr).to_equal(true);
		const EngineState& const_fm = fm;
		expect(oscillators_of(const_fm) == nullptr).to_equal(true);
		EngineState dx7{Dx7State{}};
		expect(oscillators_of(dx7)).to_be_null();
		const EngineState& const_dx7 = dx7;
		expect(oscillators_of(const_dx7)).to_be_null();
	});

	it("plays two slots as the mode's engine, and as subtractive where the mode keeps none", _{
		expect(dual_state_for(SynthMode::Ringmod, a_dual()))
		    .to_equal(EngineState{RingModState{.oscillators = a_dual()}});
		expect(dual_state_for(SynthMode::Subtractive, a_dual()))
		    .to_equal(EngineState{SubtractiveState{.oscillators = a_dual()}});
		expect(dual_state_for(SynthMode::Fm, a_dual()))
		    .to_equal(EngineState{SubtractiveState{.oscillators = a_dual()}});
		expect(dual_state_for(SynthMode::Dx7, a_dual()))
		    .to_equal(EngineState{SubtractiveState{.oscillators = a_dual()}});
		expect(dual_state_for(kUnnamedMode, a_dual()) == EngineState{SubtractiveState{.oscillators = a_dual()}})
		    .to_equal(true);
	});

	it("gives each mode its row's engine, and the first row's to a mode no row names", _{
		EngineSet set;
		for_each_row<EngineRows>([&]<class Row>(Row) {
			expect(&set.for_mode(Row::kMode) == static_cast<Engine*>(&set.of<Row>())).to_equal(true);
		});
		for (size_t a = 0; a < kModes.size(); a++) {
			for (size_t b = a + 1; b < kModes.size(); b++) {
				expect(&set.for_mode(kModes[a]) != &set.for_mode(kModes[b])).to_equal(true);
			}
		}
		expect(&set.for_mode(SynthMode::Fm)).to_equal(static_cast<Engine*>(&set.fm()));
		expect(&set.for_mode(kUnnamedMode) == static_cast<Engine*>(&set.of<SubtractiveRow>())).to_equal(true);
	});

	it("saves each row's mode under a word of its own that reads back as it", _{
		std::array<std::string_view, std::tuple_size_v<EngineRows>> words{};
		size_t i = 0;
		for_each_row<EngineRows>([&]<class Row>(Row) {
			words[i++] = to_string(Row::kMode);
			expect(parse_synth_mode(to_string(Row::kMode))).to_equal(Row::kMode);
		});
		for (size_t a = 0; a < words.size(); a++) {
			for (size_t b = a + 1; b < words.size(); b++) {
				expect(words[a] != words[b]).to_equal(true);
			}
		}
	});
});
// clang-format on

DELUGE_SPEC(engine_table_spec, engine_table_spec_body)
