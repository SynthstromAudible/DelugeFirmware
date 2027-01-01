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
#include <cstdint>

#include "support/spec_main.h"
#include <cppspec.hpp>

import deluge.dsp.core;
import deluge.instruments.classic.state;
import deluge.instruments.classic.audio.modulation;

namespace {
using deluge::dsp::UQ;
using deluge::instruments::classic::audio::modulation::resync_offset;
using deluge::instruments::classic::audio::modulation::synced_increment;
using deluge::instruments::classic::audio::modulation::synced_period_ticks;
using deluge::instruments::classic::state::LfoState;
using deluge::plugin::SyncLevel;
using deluge::plugin::SyncType;

/// A synced LFO's settings.
LfoState synced(SyncLevel level, SyncType type) {
	return {.sync_type = type, .sync_level = level};
}

// clang-format off
describe lfo_sync_spec_body("the synced LFO", ${
	it("steps a quarter note, its triplet and its dotted form from the tick inverse", _ {
		expect(synced_increment(synced(SyncLevel::Quarter, SyncType::Even), UQ<32>::from_raw(0x10000000U)).raw()).to_equal(0x400000U);
		expect(synced_increment(synced(SyncLevel::Quarter, SyncType::Triplet), UQ<32>::from_raw(0x10000000U)).raw()).to_equal(0x600000U);
		expect(synced_increment(synced(SyncLevel::Quarter, SyncType::Dotted), UQ<32>::from_raw(0x10000000U)).raw()).to_equal(0x2AAAAAU);
	});
	it("counts a quarter note's period, its triplet's and its dotted's in ticks", _ {
		expect(synced_period_ticks(synced(SyncLevel::Quarter, SyncType::Even))).to_equal(192U);
		expect(synced_period_ticks(synced(SyncLevel::Quarter, SyncType::Triplet))).to_equal(128U);
		expect(synced_period_ticks(synced(SyncLevel::Quarter, SyncType::Dotted))).to_equal(288U);
	});
	it("moves half a turn half a period in", _ {
		expect(resync_offset(synced(SyncLevel::Quarter, SyncType::Even), {.last_tick = 96, .frames_since_tick = 0, .frames_per_tick = 100}).raw()).to_equal(0x80000000U);
	});
	it("counts the time since the last tick into the offset", _ {
		expect(resync_offset(synced(SyncLevel::Quarter, SyncType::Even), {.last_tick = 0, .frames_since_tick = 4800, .frames_per_tick = 100}).raw()).to_equal(0x40000000U);
	});
	it("moves nothing (0) at the first tick or on a period boundary", _ {
		expect(resync_offset(synced(SyncLevel::Quarter, SyncType::Even), {.last_tick = 0, .frames_since_tick = 0, .frames_per_tick = 100}).raw()).to_equal(0U);
		expect(resync_offset(synced(SyncLevel::Quarter, SyncType::Even), {.last_tick = 192, .frames_since_tick = 0, .frames_per_tick = 100}).raw()).to_equal(0U);
	});
	it("wraps a resync share of a period or more to its fraction (L4)", _ {
		// A quarter at 100 frames a tick is 192 ticks: on its last tick, two ticks' frames since make the share
		// (191·100 + 200) / 19200 = 1.0052, a phase of 0.0052 of a turn
		volatile uint32_t since = 200; // not folded: the conversion is the run's
		const UQ<32> phase = resync_offset(synced(SyncLevel::Quarter, SyncType::Even),
		                                   {.last_tick = 191, .frames_since_tick = since, .frames_per_tick = 100});
		expect(phase.raw()).to_equal(static_cast<uint32_t>((19300.0F / 19200.0F - 1.0F) * 4294967296.F));
	});
	it("finds a tick count's place in its period past 2^32 ticks", _ {
		for (int64_t ticks : {int64_t{1} << 32, (int64_t{1} << 32) + 191, (int64_t{5} << 40) + 77, (int64_t{1} << 52) - 1}) {
			for (auto type : {SyncType::Even, SyncType::Triplet, SyncType::Dotted}) {
				for (auto level : {SyncLevel::Whole, SyncLevel::Quarter, SyncLevel::TwoHundredFiftySixth}) {
					const uint32_t period = synced_period_ticks(synced(level, type));
					const auto want = static_cast<uint32_t>(static_cast<uint64_t>(ticks) % period);
					const UQ<32> got = resync_offset(synced(level, type), {.last_tick = ticks, .frames_since_tick = 1, .frames_per_tick = 1000});
					expect(got.raw()).to_equal(static_cast<uint32_t>(
					    static_cast<float>((want * 1000) + 1) / static_cast<float>(period * 1000) * 4294967296.F));
				}
			}
		}
	});
});
// clang-format on

} // namespace

DELUGE_SPEC(lfo_sync_spec, lfo_sync_spec_body)
