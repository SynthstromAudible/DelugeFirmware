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

/// @file
/// @brief The pitch-shift list's cases: the sample reader's resampled loops, and the live pitch shifter.
/// @details The reader cases call `ReadHead::read_resampled` as a sample voice does, over a resident
/// region of 32-bit frames. The shifter cases render one voice's live pitch shifter over an input ring the codec has
/// filled, the shared live input ingesting each block as the first voice on its channel makes it.

#include "bench/cases.h"

#include "board_config.h" // PLACE_SDRAM_BSS, the codec ring's size
#include "definitions_cxx.hpp"
#include "instruments/classic/audio/sources/input/audio_input_port.h"
#include "instruments/classic/audio/sources/input/input_ring.h"
#include "instruments/classic/audio/sources/input/live/live_inputs.h"
#include "instruments/classic/audio/sources/input/live/pitch_shifter.h"
#include "memory/plugin_memory.h"
#include "model/sample/sample.h"
#include "processing/engines/audio_engine.h"

import std.compat;
import deluge.dsp.core;
import deluge.dsp.fixed.noise;
import deluge.dsp.fixed.interpolation;
import deluge.dsp.fixed.pitch_shift;
import deluge.dsp.fixed.sample_read;
import deluge.base.numeric.int_limits;

using deluge::dsp::fixed::kInterpolationMaxNumSamples;

namespace deluge::bench {

using dsp::ChannelSelect;
using dsp::fixed::pitch_shift::MonoLiveInput;
using dsp::fixed::pitch_shift::StereoLiveInput;

namespace {

// ── the sample reader ──────────────────────────────────────────────────────────────────────────────────────────

/// Frames of the bench region: a 128-sample block at the fastest case's rate of 4 reads 512, padded for the window.
constexpr int32_t kReaderFrames = 4096;
/// Bytes before the region's first sample: a 32-bit read ending at an 8-bit sample's top byte starts 3 before it.
constexpr int32_t kReaderLead = 4;

/// The bench region's bytes: stereo frames of a full-scale saw at the case's byte depth, written at setup.
alignas(16) std::array<uint8_t, kReaderLead + (kReaderFrames * 2 * 4)> reader_region{};

namespace sr = dsp::fixed::sample_read;

/// The bench region as a read source: one resident, final chunk, of the case's byte depth and channels.
class BenchReadSource {
public:
	int32_t channels_ = 2;
	int32_t byte_depth_ = 4;
	[[nodiscard]] std::optional<sr::FrameRun> run(int32_t frame, sr::Direction direction) const {
		const int32_t frame_bytes = channels_ * byte_depth_;
		const bool forward = direction == sr::Direction::FORWARD;
		return sr::FrameRun{.first = reinterpret_cast<const std::byte*>(reader_region.data()) + kReaderLead
		                             + (frame * frame_bytes) + byte_depth_ - 4,
		                    .frames = forward ? length_frames() - frame : frame + 1,
		                    .stride = forward ? frame_bytes : -frame_bytes,
		                    .channels = static_cast<int8_t>(channels_),
		                    .byte_depth = static_cast<int8_t>(byte_depth_)};
	}
	[[nodiscard]] int32_t channels() const { return channels_; }
	[[nodiscard]] int32_t length_frames() const { return kReaderFrames; }
	[[nodiscard]] int32_t byte_depth() const { return byte_depth_; }
	sr::Residency move_to(int32_t /*frame*/, sr::Direction /*direction*/) { return sr::Residency::READY; }
	void let_go() {}
	[[nodiscard]] std::optional<sr::ChunkSpan> span(sr::Direction direction) const {
		if (direction == sr::Direction::FORWARD) {
			return sr::ChunkSpan{.boundary = length_frames(), .floor = 0, .final = true};
		}
		return sr::ChunkSpan{.boundary = -1, .floor = length_frames() - 1, .final = true};
	}
};
static_assert(sr::read_source<BenchReadSource>);

/// The rig shared by the reader cases, made on first use: the head and the source it reads.
struct ReaderRig {
	sr::ReadHead::State head{};
	BenchReadSource source{};
	std::array<dsp::Q<31>, kMaxBlock * 2> out{};
	bool ready = false;

	/// Puts the head at the region's first frame in the play direction.
	void rewind(bool reverse) {
		head.cursor = sr::ReadHead::Reading{reverse ? kReaderFrames - 1 : 0};
		head.phase = dsp::UQ<24>{};
	}
};

ReaderRig& reader_rig() {
	static ReaderRig rig;
	return rig;
}

// ── the live pitch shifter ─────────────────────────────────────────────────────────────────────────────────────

/// The codec ring the shifter cases read: SSI_RX_BUFFER_NUM_SAMPLES interleaved frames, filled once at setup.
alignas(16) std::array<int32_t, SSI_RX_BUFFER_NUM_SAMPLES * NUM_MONO_INPUT_CHANNELS> input_ring{};

/// Storage for an object of @p T, in words so the object placed in it is aligned.
template <typename T>
using Storage = std::array<uint64_t, (sizeof(T) + 7) / 8>;
/// The live inputs' storage, in SDRAM: about 32 and 64 KB.
PLACE_SDRAM_BSS Storage<MonoLiveInput> mono_input_storage;
PLACE_SDRAM_BSS Storage<StereoLiveInput> stereo_input_storage;

/// A 32-bit hash, the murmur3 finaliser: the percussive signal's noise and burst starts.
constexpr uint32_t hash32(uint32_t x) {
	x ^= x >> 16;
	x *= 0x85eb'ca6bU;
	x ^= x >> 13;
	x *= 0xc2b2'ae35U;
	return x ^ (x >> 16);
}

/// The harness's percussive test signal on one channel at frame @p n (src/platform/device/src/audio/host.rs).
constexpr int32_t percussive_channel(uint32_t n, const std::array<uint32_t, 5>& periods, uint32_t seed) {
	const uint32_t period = periods[(n / 4096) % 5];
	const int32_t saw = static_cast<int32_t>(((n % 4096) % period) * (base::numeric::kMaxOf<uint32_t> / period)) >> 1;
	const uint32_t window = n / 6000;
	const uint32_t start = window * 6000 + hash32(window ^ seed) % 3000;
	int32_t burst = 0;
	if (n >= start && n - start < 256 * 12) {
		burst = (static_cast<int32_t>(hash32(n ^ seed)) >> 2) >> ((n - start) / 256);
	}
	return static_cast<int32_t>(static_cast<uint32_t>(saw) + static_cast<uint32_t>(burst));
}

/// The input port as the app's adapter gives it: the frame clock, the codec ring at the block's frames, stereo input
/// present; and the case's live input, as an oscillator's store hands it to its voices.
class BenchInputPort final : public synth::AudioInputPort {
public:
	[[nodiscard]] uint32_t sample_time() const override { return time_; }
	[[nodiscard]] bool stereo_input_available() const override { return true; }
	[[nodiscard]] const int32_t* ring_read_pos() const override {
		return &input_ring[(time_ % SSI_RX_BUFFER_NUM_SAMPLES) * NUM_MONO_INPUT_CHANNELS];
	}
	[[nodiscard]] const int32_t* ring_begin() const override { return input_ring.data(); }
	[[nodiscard]] const int32_t* ring_end() const override { return input_ring.data() + input_ring.size(); }
	void report_hops(int32_t /*hops_ended*/) override {}
	void report_shifter_refusal() override {}
	/// The case's live input, and the host's shifter pool.
	[[nodiscard]] synth::LiveInputs inputs() const {
		return {.mono = mono_, .stereo = stereo_, .memory = &memory::pluginMemory(), .shifters = shifters_};
	}

	/// Makes the case's input afresh in its storage: stereo, or the left channel.
	void make_input(bool stereo) {
		drop_input();
		time_ = 0;
		shifters_ = memory::pluginMemory().pool(synth::kShifterBytes, synth::kShifterAlign);
		// Placed in the storage above, destroyed by drop_input
		if (stereo) {
			stereo_input_storage.fill(0);
			stereo_ = new (stereo_input_storage.data()) StereoLiveInput(ChannelSelect::Both); // NOLINT
		}
		else {
			mono_input_storage.fill(0);
			mono_ = new (mono_input_storage.data()) MonoLiveInput(ChannelSelect::Left); // NOLINT
		}
	}
	void advance(std::size_t n) { time_ += static_cast<uint32_t>(n); }

private:
	void drop_input() {
		if (mono_ != nullptr) {
			std::destroy_at(mono_);
			mono_ = nullptr;
		}
		if (stereo_ != nullptr) {
			std::destroy_at(stereo_);
			stereo_ = nullptr;
		}
	}

	MonoLiveInput* mono_ = nullptr;
	StereoLiveInput* stereo_ = nullptr;
	plugin::BlockPoolId shifters_{};
	uint32_t time_ = 0;
};

/// The rig shared by the shifter cases: the port with its input, the shifter, the voice's noise and its output.
struct ShifterRig {
	BenchInputPort port;
	synth::PitchShifter shifter{};
	dsp::fixed::Cong noise{0x1234'5678};
	std::array<dsp::Q<31>, kMaxBlock * 2> out{};
};

ShifterRig& shifter_rig() {
	static ShifterRig rig;
	return rig;
}

/// Blocks a shifter case renders untimed at setup, so its hops are in their steady pattern: a second of input.
constexpr std::size_t kShifterWarmUpFrames = 44'100;

/// The voice's source amplitude, Q31, and its per-sample step, as an unchanging note gives them.
constexpr int32_t kShifterAmplitude = 0x3000'0000;

} // namespace

void SampleReadCase::setup(std::size_t /*n*/) {
	ReaderRig& rig = reader_rig();
	// The region is rewritten at each case's depth: the saw's word for channel-sample i, its top bytes kept
	const int32_t depth = config_.byte_depth;
	for (int32_t i = 0; i < kReaderFrames * 2; ++i) {
		const uint32_t word = static_cast<uint32_t>(i) * 0x0100'0000U;
		for (int32_t b = 0; b < depth; ++b) {
			reader_region[kReaderLead + (i * depth) + b] = static_cast<uint8_t>(word >> (8 * (4 - depth + b)));
		}
	}
	rig.ready = true;
	rig.rewind(config_.reverse);
}

void SampleReadCase::block(std::size_t n) {
	ReaderRig& rig = reader_rig();
	rig.rewind(config_.reverse);
	const int32_t channels = config_.stereo ? 2 : 1;
	rig.source.channels_ = channels;
	rig.source.byte_depth_ = config_.byte_depth;
	const sr::Direction direction = config_.reverse ? sr::Direction::REVERSE : sr::Direction::FORWARD;
	// The bench's amplitude is the word the old case passed
	sr::ReadHead::Output output{.out = rig.out,
	                            .out_channels =
	                                static_cast<int8_t>(config_.out_channels != 0 ? config_.out_channels : channels),
	                            .amplitude = dsp::Q<31>::from_raw(kShifterAmplitude),
	                            .step = dsp::Q<31>{}};
	if (config_.native) {
		sr::ReadHead::read_native(rig.head, rig.source, output, static_cast<int32_t>(n), direction);
		return;
	}
	std::byte* no_cache = nullptr;
	sr::ReadHead::read_resampled(
	    rig.head, rig.source, output, static_cast<int32_t>(n), sr::Increment::from_raw(config_.rate),
	    config_.linear ? 2 : kInterpolationMaxNumSamples, 0, no_cache, AudioEngine::readStaging(), direction);
}

void PitchShiftCase::setup(std::size_t /*n*/) {
	ShifterRig& rig = shifter_rig();
	for (uint32_t f = 0; f < SSI_RX_BUFFER_NUM_SAMPLES; ++f) {
		const bool perc = config_.percussive;
		input_ring[f * NUM_MONO_INPUT_CHANNELS] =
		    perc ? percussive_channel(f, {97, 131, 173, 211, 149}, 0) : static_cast<int32_t>(f * 0x0200'0000U);
		input_ring[f * NUM_MONO_INPUT_CHANNELS + 1] =
		    perc ? percussive_channel(f, {149, 97, 211, 131, 173}, 0x5bd1'e995U)
			     : static_cast<int32_t>(f * 0x0100'0000U);
	}
	rig.port.make_input(config_.stereo);
	const auto channel = config_.stereo ? ChannelSelect::Both : ChannelSelect::Left;
	rig.shifter.destroy();
	std::ignore = rig.shifter.create(channel, config_.phase_increment, rig.port.inputs());
	rig.noise.seed(0x1234'5678);
	for (std::size_t done = 0; done < kShifterWarmUpFrames; done += kMaxBlock) {
		block(kMaxBlock);
	}
}

void PitchShiftCase::block(std::size_t n) {
	ShifterRig& rig = shifter_rig();
	std::ignore = rig.shifter.render(rig.out.data(), static_cast<int32_t>(n), config_.phase_increment,
	                                 dsp::Q<31>::from_raw(kShifterAmplitude), dsp::Q<31>{}, kInterpolationMaxNumSamples,
	                                 synth::ring_of(rig.port), rig.port.inputs(), rig.noise);
	rig.port.advance(n);
}

} // namespace deluge::bench
