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

// The live histories an input oscillator owns (synth/sources/input/live/live_inputs.h): what each type holds, kept or
// remade on a type change, handed over by swap and freed with the store.

#include "dsp/core/fixed_point_names.h"
#include "dsp/core/stereo_sample.h"
#include "synth/sources/input/input_channel.h"
#include "synth/sources/input/live/live_input.h"
#include "synth/sources/input/live/live_inputs.h"

#include <optional>
#include <utility>

#include "synth/types/osc_type.h"

#include "support/spec_main.h"
#include <cppspec.hpp>

namespace {
using deluge::synth::InputChannel;
using deluge::synth::LiveInputStore;

/// The channel of the store's mono history, or nothing
std::optional<InputChannel> mono_channel(const LiveInputStore& store) {
	const auto* mono = store.inputs().mono;
	return mono == nullptr ? std::nullopt : std::optional{mono->channel()};
}
} // namespace

// clang-format off
describe live_inputs("deluge::synth::LiveInputStore", ${
	it("holds the left history for the left input", _ {
		const LiveInputStore store = LiveInputStore::for_type(deluge::synth::OscType::InputL);
		expect(mono_channel(store)).to_equal(InputChannel::Left);
		expect(store.inputs().stereo).to_be_null();
	});

	it("holds the right history for the right input", _ {
		const LiveInputStore store = LiveInputStore::for_type(deluge::synth::OscType::InputR);
		expect(mono_channel(store)).to_equal(InputChannel::Right);
		expect(store.inputs().stereo).to_be_null();
	});

	it("holds the stereo history and the left one for the stereo input", _ {
		const LiveInputStore store = LiveInputStore::for_type(deluge::synth::OscType::InputStereo);
		expect(store.inputs().stereo).not_().to_be_null();
		expect(store.inputs().stereo->channel()).to_equal(InputChannel::Stereo);
		expect(mono_channel(store)).to_equal(InputChannel::Left);
	});

	it("holds nothing for a type that is not an input", _ {
		for (const deluge::synth::OscType type : {deluge::synth::OscType::Saw, deluge::synth::OscType::Sample, deluge::synth::OscType::Dx7}) {
			const LiveInputStore store = LiveInputStore::for_type(type);
			expect(store.inputs().mono).to_be_null();
			expect(store.inputs().stereo).to_be_null();
		}
	});

	it("knows whether it already holds what a type reads", _ {
		const LiveInputStore left = LiveInputStore::for_type(deluge::synth::OscType::InputL);
		expect(left.holds_for(deluge::synth::OscType::InputL)).to_be_true();
		expect(left.holds_for(deluge::synth::OscType::InputR)).to_be_false();
		expect(left.holds_for(deluge::synth::OscType::InputStereo)).to_be_false();
		expect(left.holds_for(deluge::synth::OscType::Saw)).to_be_false();
		const LiveInputStore none;
		expect(none.holds_for(deluge::synth::OscType::Saw)).to_be_true();
		expect(none.holds_for(deluge::synth::OscType::InputL)).to_be_false();
		const LiveInputStore stereo = LiveInputStore::for_type(deluge::synth::OscType::InputStereo);
		expect(stereo.holds_for(deluge::synth::OscType::InputStereo)).to_be_true();
		expect(stereo.holds_for(deluge::synth::OscType::InputL)).to_be_false();
	});

	it("hands its histories over by swap", _ {
		LiveInputStore held = LiveInputStore::for_type(deluge::synth::OscType::InputL);
		const auto* left = held.inputs().mono;
		LiveInputStore next = LiveInputStore::for_type(deluge::synth::OscType::InputR);
		const auto* right = next.inputs().mono;
		held.swap(next);
		expect(held.inputs().mono).to_equal(right);
		expect(next.inputs().mono).to_equal(left);
	});

	it("gives each frame its history", _ {
		const LiveInputStore store = LiveInputStore::for_type(deluge::synth::OscType::InputStereo);
		expect(store.inputs().of<deluge::dsp::Q<31>>()).to_equal(store.inputs().mono);
		expect(store.inputs().of<deluge::dsp::StereoSample>()).to_equal(store.inputs().stereo);
	});

	it("moves its histories, leaving none behind", _ {
		LiveInputStore from = LiveInputStore::for_type(deluge::synth::OscType::InputL);
		const auto* left = from.inputs().mono;
		const LiveInputStore to = std::move(from);
		expect(to.inputs().mono).to_equal(left);
		expect(from.inputs().mono).to_be_null(); // NOLINT(bugprone-use-after-move): moved-from is empty
	});
});
// clang-format on

DELUGE_SPEC(live_inputs_spec, live_inputs)
