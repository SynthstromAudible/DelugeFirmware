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

// The live input's history (dsp/fixed/pitch_shift/input_history.cppm) and the synth's LiveInput over it, against
// the pitch shifter's input buffer in the oracle (reference_live_pitch_shifter.h): the ring, the percussiveness entries
// and the count after every block, the moving averages and the written test, for each channel and block length, and
// LiveInput's once-per-block ingest and its restart when blocks are missed.

#include "pitch_shift_workloads.h"
#include "reference_live_pitch_shifter.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <random>
#include <type_traits>
#include <utility>

#include "support/spec_main.h"
#include <cppspec.hpp>
import deluge.dsp.core;
import deluge.dsp.fixed.pitch_shift;

namespace {
namespace pw = pitch_shift_workloads;
namespace ref = deluge::dsp::test::reference_pitch_shift;
namespace ps = deluge::dsp::fixed::pitch_shift;
using deluge::dsp::Q;
using deluge::dsp::StereoSample;
using deluge::dsp::fixed::pitch_shift::InputChannel;

// The block of @p ring that starts at @p read_pos, at frame clock @p time
[[nodiscard]] deluge::dsp::fixed::pitch_shift::InputRing block_of(const pw::InputRing& ring, const int32_t* read_pos,
                                                                  uint32_t time) {
	return {.begin = ring.begin(), .end = ring.end(), .read_pos = read_pos, .now = time};
}

template <typename Frame>
[[nodiscard]] bool frame_matches(const Frame& got, const ref::ReferenceInputBuffer& want, uint32_t index) {
	if constexpr (std::is_same_v<Frame, StereoSample>) {
		return got.l.raw() == want.raw_buffer[index * 2] && got.r.raw() == want.raw_buffer[index * 2 + 1];
	}
	else {
		return got.raw() == want.raw_buffer[index];
	}
}

// Ingests @p blocks blocks of @p block_length through LiveInput and the reference buffer alike, comparing everything
// the history holds after each.
template <typename Frame>
bool ingests_as_the_buffer(InputChannel channel, pw::Signal signal, std::size_t block_length, std::size_t blocks) {
	pw::InputRing ring;
	auto input = std::make_unique<deluge::dsp::fixed::pitch_shift::LiveInput<Frame>>(channel);
	pw::PooledBuffer<ref::ReferenceInputBuffer> reference(channel);
	const int channels = channel == InputChannel::Stereo ? 2 : 1;
	uint32_t time = 0;
	for (std::size_t b = 0; b < blocks; ++b) {
		const int32_t* read_pos = ring.write(signal, time, block_length);
		input->ingest(static_cast<int32_t>(block_length), block_of(ring, read_pos, time));
		reference.get()->give_input(static_cast<int32_t>(block_length),
		                            ref::ReferencePort{.time = time, .read_pos = read_pos, .end = ring.end()}, channel);
		time += static_cast<uint32_t>(block_length);
		const auto& h = input->history();
		if (h.frames_written() != reference.get()->num_raw_samples_processed) {
			return false;
		}
		for (uint32_t e = 0; e < ps::kPercussivenessEntries; ++e) {
			if (h.percussiveness_at(e) != reference.get()->perc_buffer[e]) {
				return false;
			}
		}
		if (b % 16 == 15) {
			for (uint32_t i = 0; i < ps::kHistoryFrames; ++i) {
				if (!frame_matches(h.at(ps::RingPosition{i}), *reference.get(), i)) {
					return false;
				}
			}
			std::mt19937 rng(static_cast<uint32_t>(b));
			std::uniform_int_distribution<uint32_t> start(0, ps::kHistoryFrames - 1);
			std::uniform_int_distribution<int32_t> length(1, 70);
			for (int k = 0; k < 20; ++k) {
				const uint32_t s = start(rng);
				const int32_t len = length(rng);
				std::array<int32_t, ps::kMovingAverages> want{};
				reference.get()->get_averages_for_crossfade(want.data(), static_cast<int32_t>(s), len, channels);
				if (h.moving_averages(ps::RingPosition{s}, len) != want) {
					return false;
				}
				if (h.written(ps::RingPosition{s}) != std::cmp_less(s, reference.get()->num_raw_samples_processed)) {
					return false;
				}
			}
		}
	}
	return true;
}
} // namespace

// clang-format off
describe input_history("deluge::dsp::fixed::pitch_shift::InputHistory and deluge::dsp::fixed::pitch_shift::LiveInput", ${
	it("ingests each channel as the input buffer did, for every block length", _ {
		for (const std::size_t block : {std::size_t{1}, std::size_t{7}, std::size_t{128}, std::size_t{300}}) {
			const std::size_t blocks = (3 * ps::kHistoryFrames) / block + 1; // past three laps of the ring
			expect(ingests_as_the_buffer<Q<31>>(InputChannel::Left, pw::Signal::PERCUSSIVE, block, blocks)).to_be_true();
			expect(ingests_as_the_buffer<Q<31>>(InputChannel::Right, pw::Signal::SINE, block, blocks)).to_be_true();
			expect(ingests_as_the_buffer<StereoSample>(InputChannel::Stereo, pw::Signal::PERCUSSIVE, block, blocks))
			    .to_be_true();
		}
	});

	it("ingests a block once however many voices ask, and starts over when blocks are missed", _ {
		pw::InputRing ring;
		auto input = std::make_unique<deluge::dsp::fixed::pitch_shift::MonoLiveInput>(InputChannel::Left);
		const int32_t* first = ring.write(pw::Signal::SAW, 0, 128);
		input->ingest(128, block_of(ring, first, 0));
		input->ingest(128, block_of(ring, first, 0));
		expect(input->history().frames_written()).to_equal(128U);
		expect(input->ingested_to()).to_equal(128U);
		// The block at 256 skips the one at 128: the history starts over
		const int32_t* later = ring.write(pw::Signal::SAW, 128, 256);
		input->ingest(128, block_of(ring, later + 128 * deluge::dsp::fixed::pitch_shift::kInputRingFrameWords, 256));
		expect(input->history().frames_written()).to_equal(128U);
		expect(input->ingested_to()).to_equal(384U);
	});

	it("reads past the input ring's end from the ring's own start", _ {
		// An 8-frame ring whose frame f is left f + 1, right -(f + 1)
		std::array<int32_t, 8 * deluge::dsp::fixed::pitch_shift::kInputRingFrameWords> words{};
		for (int32_t f = 0; f < 8; ++f) {
			words[static_cast<std::size_t>(f) * 2] = f + 1;
			words[(static_cast<std::size_t>(f) * 2) + 1] = -(f + 1);
		}
		deluge::dsp::fixed::pitch_shift::MonoLiveInput input{InputChannel::Left};
		input.ingest(4, {.begin = words.data(),
		                 .end = words.data() + words.size(),
		                 .read_pos = words.data() + (6 * deluge::dsp::fixed::pitch_shift::kInputRingFrameWords),
		                 .now = 0});
		// The block is the ring's frames 6, 7, 0 and 1
		const std::array<int32_t, 4> want{7, 8, 1, 2};
		for (uint32_t i = 0; i < 4; ++i) {
			expect(input.history().at(ps::RingPosition{i}).raw()).to_equal(want[i]);
		}
	});

	it("wraps ring positions at the ring's length", _ {
		expect(ps::RingPosition{ps::kHistoryFrames + 5}.index()).to_equal(5U);
		expect((ps::RingPosition{3} - 5).index()).to_equal(ps::kHistoryFrames - 2);
		expect((ps::RingPosition{ps::kHistoryFrames - 1} + 2).index()).to_equal(1U);
		expect(ps::RingPosition{2}.since(ps::RingPosition{ps::kHistoryFrames - 3})).to_equal(5U);
	});
});
// clang-format on

DELUGE_SPEC(input_history_spec, input_history)
