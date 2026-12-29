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

// The source levels' de-zipper: when a block's levels jump instead of ramping, and the filter gain it remembers.
import deluge.instruments.classic.audio.controls;

#include <cstdint>

#include "support/spec_main.h"
#include <cppspec.hpp>
import deluge.dsp.core;
import deluge.instruments.classic.state;

namespace {
using deluge::dsp::Q;
using deluge::instruments::classic::audio::controls::SourceLevels;
using deluge::instruments::classic::state::kInstantAttack;

// clang-format off
describe source_levels_spec_body("SourceLevels", ${
	it("jumps on the first block only for an instant attack", _ {
		SourceLevels levels{};
		expect(levels.take_filter_gain(true, kInstantAttack + 1, Q<28>{})).to_equal(true);
		expect(levels.take_filter_gain(true, kInstantAttack, Q<28>{})).to_equal(false);
	});
	it("names the instant attack's threshold as the voice has always used it", _ {
		expect(kInstantAttack).to_equal(int32_t{245632});
	});
	it("jumps on a later block when the filter gain changes, and remembers the gain", _ {
		SourceLevels levels{};
		const auto gain = Q<28>::from_raw(1 << 20);
		expect(levels.take_filter_gain(false, 0, gain)).to_equal(true);
		expect(levels.filter_gain_last_time).to_equal(gain);
		expect(levels.take_filter_gain(false, 0, gain)).to_equal(false);
	});
	it("remembers the gain on a first block too", _ {
		SourceLevels levels{};
		const auto gain = Q<28>::from_raw(3 << 20);
		expect(levels.take_filter_gain(true, 0, gain)).to_equal(false);
		expect(levels.filter_gain_last_time).to_equal(gain);
	});
});
// clang-format on

} // namespace

DELUGE_SPEC(source_levels_spec, source_levels_spec_body)
