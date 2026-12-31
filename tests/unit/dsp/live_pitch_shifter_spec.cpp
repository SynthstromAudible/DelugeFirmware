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

// The live pitch shifter (dsp/fixed/pitch_shift/live_shifter.cppm, through its handle
// instruments/classic/audio/ports/pitch_shifter.cppm) over every workload (pitch_shift_workloads.h): it must
// make its records (pitch_shift_component_records.h), which differ from the legacy classes'
// (pitch_shift_workload_records.h) only on the workloads its quirk fixes reach. `./dbt test --update unit` re-records
// them.

#include "pitch_shift_component_records.h"
#include "pitch_shift_workload_records.h"
#include "pitch_shift_workloads.h"

#include "host/memory/host_memory.h"
import deluge.instruments.classic.audio.ports;
#include "plugin/memory_service.h"
#include "support/golden_update.h"
#include "support/memory/test_platform.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <memory>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <tuple>
#include <vector>

#include "support/spec_main.h"
#include <cppspec.hpp>
import deluge.dsp.core;
import deluge.dsp.fixed.noise;
import deluge.dsp.fixed.interpolation;
import deluge.dsp.fixed.pitch_shift;

using deluge::dsp::fixed::kInterpolationMaxNumSamples;

namespace {

namespace golden = deluge::test::golden;
namespace pw = pitch_shift_workloads;
using deluge::dsp::ChannelSelect;

constexpr std::string_view kHeader = "tests/unit/dsp/pitch_shift_component_records.h";

// The records are the host's: the ARM tree runs this spec as a check of them, so there it always compares.
#ifdef __arm__
constexpr bool kRecordsHere = false;
#else
constexpr bool kRecordsHere = true;
#endif

/// The one history the shifters share, as one oscillator's voices do, the host's shifter pool, and each block's view
/// of the input ring.
class WorkloadInput {
public:
	explicit WorkloadInput(ChannelSelect channel)
	    : shifters_{memory_.pool(deluge::instruments::classic::audio::ports::kShifterBytes,
		                         deluge::instruments::classic::audio::ports::kShifterAlign)} {
		if (channel == ChannelSelect::Both) {
			stereo_ = std::make_unique<deluge::dsp::fixed::pitch_shift::StereoLiveInput>(channel);
		}
		else {
			mono_ = std::make_unique<deluge::dsp::fixed::pitch_shift::MonoLiveInput>(channel);
		}
	}
	/// @brief Block @p b's view of the ring.
	[[nodiscard]] static deluge::dsp::fixed::pitch_shift::InputRing ring(const pw::BlockInput& b) {
		return {.begin = b.ring_begin, .end = b.ring_end, .read_pos = b.read_pos, .now = b.time};
	}
	/// @brief The history and the shifters' pool, as the oscillator's store hands them to its voices.
	[[nodiscard]] deluge::instruments::classic::audio::ports::LiveInputs inputs() {
		return {.mono = mono_.get(), .stereo = stereo_.get(), .memory = &memory_, .shifters = shifters_};
	}

private:
	deluge::test::TestPlatform platform_;
	deluge::host::HostMemory memory_{platform_};
	deluge::plugin::BlockPoolId shifters_;
	std::unique_ptr<deluge::dsp::fixed::pitch_shift::MonoLiveInput> mono_;
	std::unique_ptr<deluge::dsp::fixed::pitch_shift::StereoLiveInput> stereo_;
};

/// The pitch shifter as a workload system: the shared live input, and its shifters.
class ShifterSystem {
public:
	explicit ShifterSystem(ChannelSelect channel) : input_(channel) {}
	ShifterSystem(const ShifterSystem&) = delete;
	ShifterSystem& operator=(const ShifterSystem&) = delete;
	~ShifterSystem() {
		for (deluge::instruments::classic::audio::ports::PitchShifter& shifter : shifters_) {
			shifter.destroy();
		}
	}
	void create(std::size_t slot, ChannelSelect channel, int32_t phase) {
		if (!shifters_[slot].create(channel, phase, input_.inputs())) {
			std::abort(); // The pool has a block for each shifter
		}
	}
	void destroy(std::size_t slot) { shifters_[slot].destroy(); }
	[[nodiscard]] bool exists(std::size_t slot) const { return shifters_[slot].exists(); }
	[[nodiscard]] bool removable(std::size_t slot) { return shifters_[slot].may_be_removed_without_click(); }
	[[nodiscard]] int32_t render(std::size_t slot, deluge::dsp::Q<31>* out, int32_t n, const pw::BlockInput& b,
	                             deluge::dsp::fixed::Cong& noise) {
		return shifters_[slot].render(out, n, b.phase_increment, deluge::dsp::Q<31>::from_raw(b.amplitude),
		                              deluge::dsp::Q<31>::from_raw(b.amplitude_increment), b.interpolation_size,
		                              WorkloadInput::ring(b), input_.inputs(), noise);
	}

private:
	WorkloadInput input_;
	std::array<deluge::instruments::classic::audio::ports::PitchShifter, 2> shifters_{};
};

} // namespace

// clang-format off
describe live_pitch_shifter("deluge::dsp::fixed::pitch_shift::LivePitchShifter", ${
	it("renders each workload as recorded", _ {
		const bool updating = kRecordsHere && golden::updating();
		for (const pw::Workload& w : pw::all_workloads()) {
			const pw::WorkloadRecord record = pw::record<ShifterSystem>(w);
			if (updating) {
				std::ostringstream text;
				text << record;
				golden::record(kHeader, "kShifterRecords", std::string{"    // "} + w.name);
				golden::record(kHeader, "kShifterRecords", "    " + text.str() + ",");
			}
			else {
				expect(record).to_equal(pw::kShifterRecords.at(static_cast<std::size_t>(w.id)));
			}
		}
	});

	it("differs from the legacy classes only where a quirk's fix reaches", _ {
		// Q1 reaches a shifter made on a running input, Q4 an input restarted, Q14 every head that ran out within a block
		// and Q2 every pitched-up hop: what is left equal is the smallest shift up, whose hops never run out, and
		// pitching down at short blocks and over a silent start
		const std::set<pw::WorkloadId> untouched{pw::WorkloadId::UP_HALF_SINE_LEFT,
		                                         pw::WorkloadId::DOWN12_BLOCK7_PERC_LEFT,
		                                         pw::WorkloadId::SILENCE_DOWN12_LEFT};
		for (const pw::Workload& w : pw::all_workloads()) {
			const auto i = static_cast<std::size_t>(w.id);
			expect(pw::kShifterRecords.at(i) == pw::kRecordedReference.at(i)).to_equal(untouched.contains(w.id));
		}
	});

	it("plays the block it is made in, on an input already running", _ {
		// An input ingested for 20,000 frames, then a shifter made on it: until its first hop its head reads the block
		// directly, at the direct level (×8 of the rounded high word of the frame times the amplitude)
		pw::InputRing ring;
		ShifterSystem system(ChannelSelect::Left);
		const auto amplitude = deluge::dsp::Q<31>::from_raw(0x3000'0000);
		uint32_t time = 0;
		deluge::dsp::fixed::Cong noise(pw::kNoiseSeed);
		std::vector<deluge::dsp::Q<31>> out(32);
		const auto block = [&] {
			const int32_t* read_pos = ring.write(pw::Signal::PERCUSSIVE, time, 32);
			const pw::BlockInput input{.time = time, .read_pos = read_pos, .ring_begin = ring.begin(), .ring_end = ring.end(),
			                           .phase_increment = pw::kUp7, .amplitude = amplitude.raw(),
			                           .amplitude_increment = 0, .interpolation_size = kInterpolationMaxNumSamples};
			time += 32;
			return input;
		};
		// The first shifter runs the input for 20,000 frames; the second is made after them
		system.create(0, ChannelSelect::Left, pw::kUp7);
		for (int b = 0; b < 625; ++b) {
			std::ranges::fill(out, deluge::dsp::Q<31>{});
			std::ignore = system.render(0, out.data(), 32, block(), noise);
		}
		system.create(1, ChannelSelect::Left, pw::kUp7);
		const uint32_t first = time;
		std::ranges::fill(out, deluge::dsp::Q<31>{});
		const pw::BlockInput input = block();
		std::ignore = system.render(0, out.data(), 32, input, noise); // The first shifter ingests the block
		std::ranges::fill(out, deluge::dsp::Q<31>{});
		std::ignore = system.render(1, out.data(), 32, input, noise);
		bool plays_the_block = true;
		for (uint32_t i = 0; i < 32; ++i) {
			const auto frame = deluge::dsp::Q<31>::from_raw(pw::input_frame(pw::Signal::PERCUSSIVE, first + i)[0]);
			const auto want = scale_shl_wrap<3>(mul_r_as_wrap<deluge::dsp::Q<31>>(frame, amplitude));
			plays_the_block = plays_the_block && out[i].raw() == want.raw();
		}
		expect(plays_the_block).to_be_true();
	});
});
// clang-format on

DELUGE_SPEC(live_pitch_shifter_spec, live_pitch_shifter)
