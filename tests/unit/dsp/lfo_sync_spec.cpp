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

// The synced LFO's arithmetic: its phase increment from the transport's tick inverse, its period in ticks, and the
// phase a resync moves it to part-way through a period.
#include "plugin/types/sync.h"
#include "synth/modulation/lfo_sync.h"

#include <cstdint>

#include "support/spec_main.h"
#include <cppspec.hpp>

namespace {
using deluge::plugin::SyncLevel;
using deluge::plugin::SyncType;
using deluge::synth::resync_phase;
using deluge::synth::synced_period_ticks;
using deluge::synth::synced_phase_increment;

// clang-format off
describe lfo_sync_spec_body("the synced LFO", ${
	it("steps a quarter note, its triplet and its dotted form from the tick inverse", _ {
		expect(synced_phase_increment(0x10000000U, SyncLevel::Quarter, SyncType::Even)).to_equal(0x400000U);
		expect(synced_phase_increment(0x10000000U, SyncLevel::Quarter, SyncType::Triplet)).to_equal(0x600000U);
		expect(synced_phase_increment(0x10000000U, SyncLevel::Quarter, SyncType::Dotted)).to_equal(0x2AAAAAU);
	});
	it("counts a quarter note's period, its triplet's and its dotted's in ticks", _ {
		expect(synced_period_ticks(SyncLevel::Quarter, SyncType::Even)).to_equal(192U);
		expect(synced_period_ticks(SyncLevel::Quarter, SyncType::Triplet)).to_equal(128U);
		expect(synced_period_ticks(SyncLevel::Quarter, SyncType::Dotted)).to_equal(288U);
	});
	it("moves half a turn half a period in", _ {
		expect(resync_phase(SyncLevel::Quarter, SyncType::Even, 96, 0, 100).value().raw()).to_equal(0x80000000U);
	});
	it("counts the time since the last tick into the offset", _ {
		expect(resync_phase(SyncLevel::Quarter, SyncType::Even, 0, 4800, 100).value().raw()).to_equal(0x40000000U);
	});
	it("moves nothing at the first tick or on a period boundary", _ {
		expect(resync_phase(SyncLevel::Quarter, SyncType::Even, 0, 0, 100).has_value()).to_equal(false);
		expect(resync_phase(SyncLevel::Quarter, SyncType::Even, 192, 0, 100).has_value()).to_equal(false);
	});
});
// clang-format on

} // namespace

DELUGE_SPEC(lfo_sync_spec, lfo_sync_spec_body)
