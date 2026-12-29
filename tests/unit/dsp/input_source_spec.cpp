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
// A live input's source (instruments/classic/audio/sources/input/input_source.h) and the host's shifter pool: a
// pitch-shifted voice takes its shifter's block from the pool and gives it back, and renders silence while the pool has
// no block free.

#include "instruments/classic/audio/sources/input/input_source.h"
#include "plugin/memory_service.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

#include "host/memory/host_memory.h"
#include "instruments/classic/audio/sources/backend.h"
#include "instruments/classic/audio/sources/input/audio_input_port.h"
#include "instruments/classic/audio/sources/input/live/live_inputs.h"
#include "support/memory/test_platform.h"

#include "support/spec_main.h"
#include <cppspec.hpp>
import deluge.dsp.core;
import deluge.dsp.fixed.noise;
import deluge.instruments.classic.types;

namespace {
using deluge::instruments::classic::types::OscType;
using deluge::synth::LiveInputStore;

/// The unity phase increment: the input at its natural rate.
constexpr uint32_t kUnity = 16777216;
constexpr int32_t kFrames = 16;

/// A live input whose ring holds a steady signal, counting the refusals it is told of.
class SteadyPort final : public deluge::synth::AudioInputPort {
public:
	[[nodiscard]] uint32_t sample_time() const override { return 0; }
	[[nodiscard]] bool stereo_input_available() const override { return false; }
	[[nodiscard]] const int32_t* ring_begin() const override { return ring_.data(); }
	[[nodiscard]] const int32_t* ring_read_pos() const override { return ring_.data(); }
	[[nodiscard]] const int32_t* ring_end() const override { return ring_.data() + ring_.size(); }
	void report_hops(int32_t /*hops_ended*/) override {}
	void report_shifter_refusal() override { refusals_++; }
	[[nodiscard]] int refusals() const { return refusals_; }

private:
	std::vector<int32_t> ring_ = std::vector<int32_t>(256, 0x1000'0000);
	int refusals_ = 0;
};

/// A left-input voice's source over a host memory, its oscillator's store, and the port.
struct Voice {
	deluge::test::TestPlatform platform;
	deluge::host::HostMemory memory{platform};
	LiveInputStore store = LiveInputStore::for_type(OscType::InputL, memory);
	SteadyPort port;
	deluge::synth::InputSource source{&port};
	deluge::dsp::fixed::Cong noise{0x1234'5678};
	std::array<deluge::dsp::Q<31>, kFrames * 2> scratch{};

	Voice() {
		source.bind_port(&port, &store.inputs());
		std::ignore = source.note_on({.osc_type = OscType::InputL});
	}
	~Voice() { source.unassign(false); }
	Voice(const Voice&) = delete;
	Voice& operator=(const Voice&) = delete;

	/// @brief Renders one block at @p phase_increment into a zeroed buffer.
	/// @return The buffer.
	std::array<deluge::dsp::Q<31>, kFrames> render(uint32_t phase_increment) {
		std::array<deluge::dsp::Q<31>, kFrames> out{};
		deluge::synth::SourceBlock block{};
		block.osc_buffer = out.data();
		block.num_samples = kFrames;
		block.source_amplitude = deluge::dsp::Q<31>::from_raw(0x4000'0000);
		block.phase_increment = deluge::dsp::UQ<32>::from_raw(phase_increment);
		block.stereo_scratch = scratch;
		block.noise = &noise;
		block.input.interpolation_buffer_size = 2;
		std::ignore = source.render(block);
		return out;
	}
};

/// @return Whether every sample of @p out is zero.
bool silent(std::span<const deluge::dsp::Q<31>> out) {
	return std::ranges::all_of(out, [](deluge::dsp::Q<31> s) { return s.raw() == 0; });
}
} // namespace

// clang-format off
describe input_source("deluge::synth::InputSource", ${
	it("takes its shifter's block from the host's pool and gives it back", _ {
		Voice voice;
		const deluge::plugin::BlockPoolId pool = voice.store.inputs().shifters;
		expect(static_cast<bool>(pool)).to_be_true();
		std::ignore = voice.render(kUnity * 2);
		expect(voice.memory.taken(pool)).to_equal(std::size_t{1});
		voice.source.unassign(false);
		expect(voice.memory.taken(pool)).to_equal(std::size_t{0});
	});
	it("renders silence while the pool has no block free, and counts the refusal", _ {
		Voice voice;
		const deluge::plugin::BlockPoolId pool = voice.store.inputs().shifters;
		std::vector<void*> held;
		for (void* block = voice.memory.take(pool); block != nullptr; block = voice.memory.take(pool)) {
			held.push_back(block);
		}
		expect(silent(voice.render(kUnity * 2))).to_be_true();
		expect(voice.port.refusals()).to_equal(1);
		expect(silent(voice.render(kUnity))).to_be_false();
		expect(voice.port.refusals()).to_equal(1);
		for (void* block : held) {
			voice.memory.give(pool, block);
		}
	});
	it("asks one pool for every input oscillator", _ {
		Voice voice;
		const LiveInputStore stereo = LiveInputStore::for_type(OscType::InputStereo, voice.memory);
		expect(stereo.inputs().shifters.id).to_equal(voice.store.inputs().shifters.id);
		const LiveInputStore none = LiveInputStore::for_type(OscType::Sine, voice.memory);
		expect(static_cast<bool>(none.inputs().shifters)).to_be_false();
	});
});
// clang-format on

DELUGE_SPEC(input_source_spec, input_source)
