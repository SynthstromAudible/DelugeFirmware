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

// The synth's own vocabulary: its limits, the LFO slots and bend ranges, PatchSource's derived counts, and the
// voice-priority count, each with the value the app has always used.
#include "plugin/types/voice_priority.h"

#include <cstddef>
#include <cstdint>
#include <utility>

#include "support/spec_main.h"
#include <cppspec.hpp>

import deluge.dsp.fixed.sample_read;
import deluge.instruments.classic.types;
import deluge.instruments.classic.patch;

namespace {
using namespace deluge::instruments::classic::types;
using namespace deluge::instruments::classic::patch;
using namespace deluge::dsp::fixed::sample_read;

// clang-format off
describe synth_limits_spec_body("the synth's limits", ${
	it("keeps each limit's value", _ {
		expect(kNumEnvelopes).to_equal(int32_t{4});
		expect(kNumModulators).to_equal(int32_t{2});
		expect(kMaxNumVoicesUnison).to_equal(int32_t{8});
		expect(kNumExpressionDimensions).to_equal(int32_t{3});
		expect(kNumSources).to_equal(int32_t{2});
	});
	it("numbers the LFO slots and the bend ranges as the app does", _ {
		expect(kLfo1).to_equal(std::size_t{0});
		expect(kLfo2).to_equal(std::size_t{1});
		expect(kLfo3).to_equal(std::size_t{2});
		expect(kLfo4).to_equal(std::size_t{3});
		expect(kLfoSlots).to_equal(std::size_t{4});
		expect(kBendRangeMain).to_equal(std::size_t{0});
		expect(kBendRangeFingerLevel).to_equal(std::size_t{1});
	});
	it("derives the patch-source counts from PatchSource", _ {
		expect(kNumPatchSources).to_equal(static_cast<int32_t>(std::to_underlying(PatchSource::None)));
		expect(std::to_underlying(kFirstLocalSource)).to_equal(std::to_underlying(PatchSource::Envelope0));
		expect(deluge::plugin::kNumVoicePriorities).to_equal(std::size_t{3});
	});
});

describe synth_types_body("the synth's loop and MIDI-characteristic words", ${
	it("keeps LoopType's and MidiCharacteristic's numbers", _ {
		expect(std::to_underlying(LoopType::None)).to_equal(0);
		expect(std::to_underlying(LoopType::LowLevel)).to_equal(1);
		expect(std::to_underlying(LoopType::TimeStretcherLevelIfActive)).to_equal(2);
		expect(std::to_underlying(MidiCharacteristic::Note)).to_equal(0);
		expect(std::to_underlying(MidiCharacteristic::Channel)).to_equal(1);
	});
});
// clang-format on

} // namespace

DELUGE_SPEC(synth_limits_spec, synth_limits_spec_body, synth_types_body)
