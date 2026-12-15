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

#include "effects/delay.h"

#include "chain_workloads.h"

#include <array>
#include <cppspec.hpp>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <utility>
#include <vector>

#include "support/spec_main.h"

using namespace deluge::effects;
using deluge::dsp::Q;
using deluge::dsp::StereoSample;
namespace cw = chain_workloads;

namespace {

/// The neutral rate, and a rate whose tape is 1,024 frames, so it wraps within a few blocks.
constexpr Q<24> kNeutralRate = Q<24>::from_raw(16777216);
constexpr Q<24> kShortRate = Q<24>::from_raw(16777216 * 16);
constexpr uint32_t kTickInverse = 0x00800000;

/// @return A digital delay's settings, not synced.
constexpr DelayState digital() {
	return {.ping_pong = true,
	        .type = DelayType::Digital,
	        .sync_type = deluge::plugin::SyncType::Even,
	        .sync_level = deluge::plugin::SyncLevel::None};
}

/// An arena and a delay counted in it, as an owner whose type is digital holds them; the tapes go back at the end.
struct Rig {
	DelayArena arena{cw::kArenaMemory};
	Delay delay{arena};

	Rig() {
		DelayChange change = delay.prepare(DelayType::Digital);
		delay.commit(DelayType::Digital, change);
		delay.finish(change);
	}
	~Rig() {
		DelayChange off = delay.prepare(DelayType::Off);
		delay.commit(DelayType::Off, off);
		delay.finish(off);
	}
	Rig(const Rig&) = delete;
	Rig& operator=(const Rig&) = delete;
};

/// One threshold of the abandon table: a feedback and the repeats it leaves the delay sounding for.
struct Repeats {
	int32_t feedback;
	int repeats;
};

constexpr std::array<Repeats, 13> kRepeats{{{33554431, 1},
                                            {100663296, 2},
                                            {218103808, 3},
                                            {318767103, 4},
                                            {352321535, 5},
                                            {452984831, 6},
                                            {520093695, 9},
                                            {637534207, 12},
                                            {704643071, 13},
                                            {771751935, 18},
                                            {838860799, 24},
                                            {939524095, 40},
                                            {1040187391, 110}}};

/// The feedback at and above which the delay never gives its tapes back.
constexpr int32_t kNeverAbandons = 1040187392;

/// @return Block @p block's input frame @p i, while sound comes in: a pseudo-random signal, its right channel half
/// its left so a ping-pong's summed input is not silence.
StereoSample input(int block, std::size_t i) {
	const auto v =
	    static_cast<int32_t>((static_cast<uint32_t>(block) * 128U + static_cast<uint32_t>(i)) * 2654435761U) >> 4;
	return {.l = Q<31>::from_raw(v), .r = Q<31>::from_raw(v / 2)};
}

/// @return The FNV-1a hash of a delay's output over 200 blocks whose rate moves twice: from the short rate to one
/// just below it (whose tape is the primary's size, so each settled block refuses it), then to 2.5 times it.
uint64_t rate_change_hash() {
	Rig rig;
	uint64_t hash = 1469598103934665603ULL;
	std::vector<StereoSample> buffer(128);
	for (int block = 0; block < 200; ++block) {
		const int32_t rate = block < 20 ? kShortRate.raw() : block < 120 ? kShortRate.raw() - 64 : 16777216 * 40;
		const bool sound = block < 10;
		for (std::size_t i = 0; i < buffer.size(); ++i) {
			buffer[i] = sound ? input(block, i) : StereoSample{};
		}
		const Delay::State state =
		    rig.delay.begin_block(Q<24>::from_raw(rate), Q<31>::from_raw(0x30000000), digital(), kTickInverse, sound);
		rig.delay.process(buffer, state, true);
		for (const StereoSample& frame : buffer) {
			for (const int32_t word : {frame.l.raw(), frame.r.raw()}) {
				hash = (hash ^ static_cast<uint32_t>(word)) * 1099511628211ULL;
			}
		}
	}
	return hash;
}

// clang-format off
describe delay("the delay", ${
	it("feedback below 256 does not start the delay", _ {
		Rig rig;
		const Delay::State state = rig.delay.begin_block(kNeutralRate, Q<31>::from_raw(255), digital(), kTickInverse);
		expect(state.active).to_equal(false);
		expect(rig.delay.is_active()).to_equal(false);
	});
	it("feedback 256 starts it", _ {
		Rig rig;
		const Delay::State state = rig.delay.begin_block(kNeutralRate, Q<31>::from_raw(256), digital(), kTickInverse);
		expect(state.active).to_equal(true);
		expect(rig.delay.is_active()).to_equal(true);
	});
	it("repeats until abandon follow the feedback", _ {
		for (const Repeats& want : kRepeats) {
			Rig rig;
			std::ignore = rig.delay.begin_block(kNeutralRate, Q<31>::from_raw(want.feedback), digital(), kTickInverse);
			const std::optional<uint8_t> repeats = rig.delay.repeats_until_abandon();
			expect(repeats).to_have_value();
			expect(int{repeats.value_or(0)}).to_equal(want.repeats);
		}
		Rig rig;
		std::ignore = rig.delay.begin_block(kNeutralRate, Q<31>::from_raw(kNeverAbandons), digital(), kTickInverse);
		expect(rig.delay.repeats_until_abandon()).not_().to_have_value();
	});
	it("a never-abandoning delay stays sounding", _ {
		Rig rig;
		std::vector<StereoSample> buffer(128);
		for (int block = 0; block < 50; ++block) {
			const bool sound = block == 0;
			for (std::size_t i = 0; i < buffer.size(); ++i) {
				buffer[i] = sound ? input(block, i) : StereoSample{};
			}
			const Delay::State state = rig.delay.begin_block(kShortRate, Q<31>::from_raw(kNeverAbandons), digital(),
			                                                 kTickInverse, sound);
			rig.delay.process(buffer, state, true);
		}
		expect(rig.delay.repeats_until_abandon()).not_().to_have_value();
		expect(rig.delay.is_active()).to_equal(true);
	});
	it("an Off delay counts a silenced block", _ {
		DelayArena arena{cw::kArenaMemory};
		Delay delay{arena};
		DelayState off = digital();
		off.type = DelayType::Off;
		std::ignore = delay.begin_block(kNeutralRate, Q<31>::from_raw(256), off, kTickInverse, true);
		expect(arena.off_silenced_blocks()).to_equal(uint32_t{1});
		std::ignore = delay.begin_block(kNeutralRate, Q<31>::from_raw(255), off, kTickInverse, true);
		expect(arena.off_silenced_blocks()).to_equal(uint32_t{1});
		std::ignore = delay.begin_block(kNeutralRate, Q<31>::from_raw(256), off, kTickInverse, false);
		expect(arena.off_silenced_blocks()).to_equal(uint32_t{1});
		expect(delay.is_active()).to_equal(false);
	});
	it("a rate change refuses the tape of the primary's size, rendering as it always did", _ {
		// The hash the old API (setupWorkingState) gave for this scenario, recorded before the rewrite.
		expect(rate_change_hash()).to_equal(uint64_t{2430787527175371873ULL});
	});
});
// clang-format on

} // namespace

DELUGE_SPEC(delay_spec, delay)
