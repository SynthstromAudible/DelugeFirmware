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

// The live histories an input oscillator owns (instruments/classic/audio/ports/live_inputs.cppm): what each
// type holds, kept or remade on a type change, handed over by swap, and allocated and freed through the memory the
// store was made from.

import deluge.instruments.classic.audio.ports;

#include <optional>
#include <utility>

#include "host/memory/host_memory.h"
#include "plugin/types/placement.h"
#include "support/memory/test_platform.h"

#include "support/spec_main.h"
#include <cppspec.hpp>
import deluge.dsp.core;
import deluge.dsp.fixed.pitch_shift;
import deluge.instruments.classic.types;

namespace {
using deluge::dsp::ChannelSelect;
using deluge::instruments::classic::audio::ports::LiveInputStore;

/// The channel of the store's mono history, or nothing
std::optional<ChannelSelect> mono_channel(const LiveInputStore& store) {
	const auto* mono = store.inputs().mono;
	return mono == nullptr ? std::nullopt : std::optional{mono->channels()};
}
/// A host memory over a test platform, which the specs count through.
struct TestMemory {
	deluge::test::TestPlatform platform;
	deluge::host::HostMemory service{platform};
};
} // namespace

// clang-format off
describe live_inputs("deluge::instruments::classic::audio::ports::LiveInputStore", ${
	it("holds the left history for the left input", _ {
		TestMemory memory;
		const LiveInputStore store = LiveInputStore::for_type(deluge::instruments::classic::types::OscType::InputL, memory.service);
		expect(mono_channel(store)).to_equal(ChannelSelect::Left);
		expect(store.inputs().stereo).to_be_null();
	});

	it("holds the right history for the right input", _ {
		TestMemory memory;
		const LiveInputStore store = LiveInputStore::for_type(deluge::instruments::classic::types::OscType::InputR, memory.service);
		expect(mono_channel(store)).to_equal(ChannelSelect::Right);
		expect(store.inputs().stereo).to_be_null();
	});

	it("holds the stereo history and the left one for the stereo input", _ {
		TestMemory memory;
		const LiveInputStore store = LiveInputStore::for_type(deluge::instruments::classic::types::OscType::InputStereo, memory.service);
		expect(store.inputs().stereo).not_().to_be_null();
		expect(store.inputs().stereo->channels()).to_equal(ChannelSelect::Both);
		expect(mono_channel(store)).to_equal(ChannelSelect::Left);
	});

	it("holds nothing for a type that is not an input", _ {
		TestMemory memory;
		for (const deluge::instruments::classic::types::OscType type : {deluge::instruments::classic::types::OscType::Saw, deluge::instruments::classic::types::OscType::Sample, deluge::instruments::classic::types::OscType::Dx7}) {
			const LiveInputStore store = LiveInputStore::for_type(type, memory.service);
			expect(store.inputs().mono).to_be_null();
			expect(store.inputs().stereo).to_be_null();
		}
		expect(memory.platform.allocations()).to_equal(std::size_t{0});
	});

	it("knows whether it already holds what a type reads", _ {
		TestMemory memory;
		const LiveInputStore left = LiveInputStore::for_type(deluge::instruments::classic::types::OscType::InputL, memory.service);
		expect(left.holds_for(deluge::instruments::classic::types::OscType::InputL)).to_be_true();
		expect(left.holds_for(deluge::instruments::classic::types::OscType::InputR)).to_be_false();
		expect(left.holds_for(deluge::instruments::classic::types::OscType::InputStereo)).to_be_false();
		expect(left.holds_for(deluge::instruments::classic::types::OscType::Saw)).to_be_false();
		const LiveInputStore none;
		expect(none.holds_for(deluge::instruments::classic::types::OscType::Saw)).to_be_true();
		expect(none.holds_for(deluge::instruments::classic::types::OscType::InputL)).to_be_false();
		const LiveInputStore stereo = LiveInputStore::for_type(deluge::instruments::classic::types::OscType::InputStereo, memory.service);
		expect(stereo.holds_for(deluge::instruments::classic::types::OscType::InputStereo)).to_be_true();
		expect(stereo.holds_for(deluge::instruments::classic::types::OscType::InputL)).to_be_false();
	});

	it("hands its histories over by swap", _ {
		TestMemory memory;
		LiveInputStore held = LiveInputStore::for_type(deluge::instruments::classic::types::OscType::InputL, memory.service);
		const auto* left = held.inputs().mono;
		LiveInputStore next = LiveInputStore::for_type(deluge::instruments::classic::types::OscType::InputR, memory.service);
		const auto* right = next.inputs().mono;
		held.swap(next);
		expect(held.inputs().mono).to_equal(right);
		expect(next.inputs().mono).to_equal(left);
	});

	it("gives each frame its history", _ {
		TestMemory memory;
		const LiveInputStore store = LiveInputStore::for_type(deluge::instruments::classic::types::OscType::InputStereo, memory.service);
		expect(store.inputs().of<deluge::dsp::Q<31>>()).to_equal(store.inputs().mono);
		expect(store.inputs().of<deluge::dsp::StereoSample>()).to_equal(store.inputs().stereo);
	});

	it("moves its histories, leaving none behind", _ {
		TestMemory memory;
		LiveInputStore from = LiveInputStore::for_type(deluge::instruments::classic::types::OscType::InputL, memory.service);
		const auto* left = from.inputs().mono;
		const LiveInputStore to = std::move(from);
		expect(to.inputs().mono).to_equal(left);
		expect(from.inputs().mono).to_be_null(); // NOLINT(bugprone-use-after-move): moved-from is empty
	});

	it("allocates each history through its memory, and frees it there", _ {
		TestMemory memory;
		{
			const LiveInputStore store = LiveInputStore::for_type(deluge::instruments::classic::types::OscType::InputStereo, memory.service);
			expect(memory.platform.live_at(deluge::plugin::Placement::Fast)).to_equal(std::size_t{2});
		}
		expect(memory.platform.live_at(deluge::plugin::Placement::Fast)).to_equal(std::size_t{0});
		expect(memory.platform.stray_frees()).to_equal(std::size_t{0});
	});

	it("leaves a history its memory refuses absent, and holds the rest", _ {
		TestMemory memory;
		memory.platform.refuse_from(1);
		const LiveInputStore store = LiveInputStore::for_type(deluge::instruments::classic::types::OscType::InputStereo, memory.service);
		expect(store.inputs().mono).not_().to_be_null();
		expect(store.inputs().stereo).to_be_null();
		expect(store.holds_for(deluge::instruments::classic::types::OscType::InputStereo)).to_be_false();
		expect(memory.platform.live_at(deluge::plugin::Placement::Fast)).to_equal(std::size_t{1});
		expect(static_cast<bool>(store.inputs().shifters)).to_be_false(); // the pool's chunk is refused too
	});

	it("does not hold what an input type reads without its shifters' pool", _ {
		TestMemory memory;
		memory.platform.refuse_from(1);
		const LiveInputStore store = LiveInputStore::for_type(deluge::instruments::classic::types::OscType::InputL, memory.service);
		expect(store.inputs().mono).not_().to_be_null();
		expect(static_cast<bool>(store.inputs().shifters)).to_be_false();
		expect(store.holds_for(deluge::instruments::classic::types::OscType::InputL)).to_be_false();
	});

	it("frees swapped histories through the memory that gave them", _ {
		TestMemory first;
		TestMemory second;
		LiveInputStore held = LiveInputStore::for_type(deluge::instruments::classic::types::OscType::InputL, first.service);
		{
			LiveInputStore next = LiveInputStore::for_type(deluge::instruments::classic::types::OscType::InputR, second.service);
			held.swap(next);
		}
		expect(first.platform.live_at(deluge::plugin::Placement::Fast)).to_equal(std::size_t{0});
		expect(second.platform.live_at(deluge::plugin::Placement::Fast)).to_equal(std::size_t{1});
		expect(first.platform.stray_frees() + second.platform.stray_frees()).to_equal(std::size_t{0});
	});
});
// clang-format on

DELUGE_SPEC(live_inputs_spec, live_inputs)
