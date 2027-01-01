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
// A live input's source: the host's shifter pool (a pitch-shifted voice takes its shifter's block from the pool and
// gives it back, and renders silence while the pool has no block free), and the channels it routes into the voice's
// buffer, mono, stereo and panned for a stereo-unison part.

#include "plugin/memory_service.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

#include "host/memory/host_memory.h"
import deluge.instruments.classic.audio.backend;
import deluge.instruments.classic.audio.ports;
import deluge.instruments.classic.audio.sources;
#include "support/memory/test_platform.h"

#include "support/spec_main.h"
#include <cppspec.hpp>
import deluge.dsp.core;
import deluge.dsp.fixed.noise;
import deluge.instruments.classic.types;

namespace {
using Input = deluge::instruments::classic::audio::sources::InputSource;
using deluge::dsp::Q;
using deluge::instruments::classic::audio::ports::LiveInputStore;
using deluge::instruments::classic::types::OscType;

/// The unity phase increment: the input at its natural rate.
constexpr uint32_t kUnity = 16777216;
constexpr int32_t kFrames = 16;

/// A live input whose ring holds a steady signal, counting the refusals it is told of.
class SteadyPort final : public deluge::instruments::classic::audio::ports::AudioInputPort {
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
	Input source{&port};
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
		deluge::instruments::classic::audio::backend::SourceBlock block{};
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
constexpr int32_t kLeft = 0x1000'0000;
constexpr int32_t kRight = 0x0800'0000;

/// A live input whose ring holds frames of a steady left and right, with or without a stereo input plugged, its clock
/// and read position moving on a block at a time.
class StereoPort final : public deluge::instruments::classic::audio::ports::AudioInputPort {
public:
	bool stereo = true;
	[[nodiscard]] uint32_t sample_time() const override { return time_; }
	[[nodiscard]] bool stereo_input_available() const override { return stereo; }
	[[nodiscard]] const int32_t* ring_begin() const override { return ring_.data(); }
	[[nodiscard]] const int32_t* ring_read_pos() const override { return ring_.data() + ((2 * time_) % ring_.size()); }
	[[nodiscard]] const int32_t* ring_end() const override { return ring_.data() + ring_.size(); }
	void report_hops(int32_t /*hops_ended*/) override {}
	void report_shifter_refusal() override { refusals++; }
	int refusals = 0;
	/// @brief Moves the clock and the read position on by @p frames.
	void advance(uint32_t frames) { time_ += frames; }

private:
	uint32_t time_ = 0;
	std::array<int32_t, 512> ring_ = [] {
		std::array<int32_t, 512> ring{};
		for (size_t i = 0; i < ring.size(); i += 2) {
			ring[i] = kLeft;
			ring[i + 1] = kRight;
		}
		return ring;
	}();
};

/// An input voice-source of @p type over a stereo port, rendering 16 frames into a buffer twice that.
struct Rig {
	deluge::test::TestPlatform platform;
	deluge::host::HostMemory memory{platform};
	LiveInputStore store;
	StereoPort port;
	Input source{&port};
	deluge::dsp::fixed::Cong noise{0x1234'5678};
	std::array<Q<31>, kFrames * 2> scratch{};
	std::array<Q<31>, kFrames * 2> out{};
	bool stereo_buffer = false;
	bool unison = false;
	deluge::dsp::Q<30> pan_l = deluge::dsp::Q<30>::from_raw(1 << 30);
	deluge::dsp::Q<30> pan_r = deluge::dsp::Q<30>::from_raw(1 << 28);

	explicit Rig(OscType type, bool stereo_input = true, bool with_history = true)
	    : store{with_history ? LiveInputStore::for_type(type, memory) : LiveInputStore{}} {
		port.stereo = stereo_input;
		source.bind_port(&port, &store.inputs());
		std::ignore = source.note_on({.osc_type = type});
	}
	~Rig() { source.unassign(false); }
	Rig(const Rig&) = delete;
	Rig& operator=(const Rig&) = delete;

	/// @brief Renders one block at @p increment (UQ8.24) into the buffer.
	void render(uint32_t increment) {
		deluge::instruments::classic::audio::backend::SourceBlock block{};
		block.osc_buffer = out.data();
		block.num_samples = kFrames;
		block.stereo_buffer = stereo_buffer;
		block.stereo_unison = unison;
		block.amplitude_l = pan_l;
		block.amplitude_r = pan_r;
		block.source_amplitude = Q<31>::from_raw(0x2000'0000);
		block.amplitude_increment = Q<31>::from_raw(0x1000);
		block.phase_increment = deluge::dsp::UQ<32>::from_raw(increment);
		block.stereo_scratch = scratch;
		block.noise = &noise;
		block.input.interpolation_buffer_size = 2;
		std::ignore = source.render(block);
		port.advance(kFrames);
	}
};

/// @return Input word @p word at the amplitude of frame @p frame (stepped before each frame), as the source levels it.
Q<31> levelled(int32_t word, int32_t frame) {
	const Q<31> amplitude = Q<31>::from_raw(0x2000'0000 + (0x1000 * (frame + 1)));
	return scale_shl_wrap<3>(mul_as_wrap<Q<31>>(Q<31>::from_raw(word), amplitude));
}
} // namespace

// clang-format off
describe input_source("the classic live-input source", ${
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
	it("plays the left input, or the right one when a stereo input is plugged", _ {
		Rig left{OscType::InputL};
		left.render(kUnity);
		Rig right{OscType::InputR};
		right.render(kUnity);
		Rig mic{OscType::InputR, false};
		mic.render(kUnity);
		for (int32_t i = 0; i < kFrames; i++) {
			expect(left.out[i].raw()).to_equal(levelled(kLeft, i).raw());
			expect(right.out[i].raw()).to_equal(levelled(kRight, i).raw());
			expect(mic.out[i].raw()).to_equal(levelled(kLeft, i).raw());
		}
	});
	it("plays a stereo input interleaved into a stereo buffer, and condensed into a mono one", _ {
		Rig wide{OscType::InputStereo};
		wide.stereo_buffer = true;
		wide.render(kUnity);
		Rig narrow{OscType::InputStereo};
		narrow.render(kUnity);
		Rig mic{OscType::InputStereo, false};
		mic.render(kUnity);
		const int32_t condensed = (kLeft >> 1) + (kRight >> 1);
		for (int32_t i = 0; i < kFrames; i++) {
			expect(wide.out[(2 * i)].raw()).to_equal(levelled(kLeft, i).raw());
			expect(wide.out[(2 * i) + 1].raw()).to_equal(levelled(kRight, i).raw());
			expect(narrow.out[i].raw()).to_equal(levelled(condensed, i).raw());
			expect(mic.out[i].raw()).to_equal(levelled(kLeft, i).raw());
		}
	});
	it("pans a mono input's stereo-unison part across the frame", _ {
		Rig rig{OscType::InputL};
		rig.stereo_buffer = true;
		rig.unison = true;
		rig.render(kUnity);
		for (int32_t i = 0; i < kFrames; i++) {
			const deluge::dsp::StereoSample want = deluge::dsp::panned_mono(levelled(kLeft, i), rig.pan_l, rig.pan_r);
			expect(rig.out[(2 * i)].raw()).to_equal(want.l.raw());
			expect(rig.out[(2 * i) + 1].raw()).to_equal(want.r.raw());
		}
	});
	it("pans a pitch-shifted mono input's stereo-unison part as the unpanned shift", _ {
		Rig plain{OscType::InputL};
		plain.render(kUnity * 2);
		Rig rig{OscType::InputL};
		rig.stereo_buffer = true;
		rig.unison = true;
		rig.render(kUnity * 2);
		for (int32_t i = 0; i < kFrames; i++) {
			const deluge::dsp::StereoSample want = deluge::dsp::panned_mono(plain.out[i], rig.pan_l, rig.pan_r);
			expect(rig.out[(2 * i)].raw()).to_equal(want.l.raw());
			expect(rig.out[(2 * i) + 1].raw()).to_equal(want.r.raw());
		}
	});
	it("frees a shifter back at the natural rate once it would not click", _ {
		Rig rig{OscType::InputL};
		const deluge::plugin::BlockPoolId pool = rig.store.inputs().shifters;
		rig.render(kUnity * 2);
		expect(rig.memory.taken(pool)).to_equal(std::size_t{1});
		for (int block = 0; block < 400 && rig.memory.taken(pool) != 0; block++) {
			rig.render(kUnity);
		}
		expect(rig.memory.taken(pool)).to_equal(std::size_t{0});
	});
	it("pans a stereo input's stereo-unison part channel by channel", _ {
		Rig rig{OscType::InputStereo};
		rig.stereo_buffer = true;
		rig.unison = true;
		rig.render(kUnity);
		for (int32_t i = 0; i < kFrames; i++) {
			const deluge::dsp::StereoSample want =
			    deluge::dsp::panned_stereo(levelled(kLeft, i), levelled(kRight, i), rig.pan_l, rig.pan_r);
			expect(rig.out[(2 * i)].raw()).to_equal(want.l.raw());
			expect(rig.out[(2 * i) + 1].raw()).to_equal(want.r.raw());
		}
	});
	it("pans a pitch-shifted stereo input's stereo-unison part as the unpanned shift, channel by channel", _ {
		Rig plain{OscType::InputStereo};
		plain.stereo_buffer = true;
		Rig rig{OscType::InputStereo};
		rig.stereo_buffer = true;
		rig.unison = true;
		for (int block = 0; block < 4; block++) {
			plain.out.fill(Q<31>{});
			rig.out.fill(Q<31>{});
			plain.render(kUnity * 2);
			rig.render(kUnity * 2);
		}
		expect(silent(plain.out)).to_be_false();
		for (int32_t i = 0; i < kFrames; i++) {
			const deluge::dsp::StereoSample want =
			    deluge::dsp::panned_stereo(plain.out[2 * i], plain.out[(2 * i) + 1], rig.pan_l, rig.pan_r);
			expect(rig.out[(2 * i)].raw()).to_equal(want.l.raw());
			expect(rig.out[(2 * i) + 1].raw()).to_equal(want.r.raw());
		}
	});
	it("renders a pitched input with no history as silence, and counts no refusal", _ {
		Rig rig{OscType::InputL, true, false};
		rig.render(kUnity * 2);
		expect(silent(rig.out)).to_be_true();
		expect(rig.port.refusals).to_equal(0);
	});
	it("shifts a stereo input into a mono buffer within the buffer, the mean of its sides", _ {
		Rig wide{OscType::InputStereo};
		wide.stereo_buffer = true;
		Rig rig{OscType::InputStereo};
		rig.out.fill(Q<31>::from_raw(0x5A5A'5A5A));
		for (int block = 0; block < 4; block++) {
			wide.out.fill(Q<31>{});
			std::fill_n(rig.out.begin(), kFrames, Q<31>{});
			wide.render(kUnity * 2);
			rig.render(kUnity * 2);
		}
		const std::span<const Q<31>> tail = std::span{rig.out}.subspan(kFrames);
		expect(std::ranges::all_of(tail, [](Q<31> s) { return s.raw() == 0x5A5A'5A5A; })).to_be_true();
		expect(silent(std::span{rig.out}.first(kFrames))).to_be_false();
		for (int32_t i = 0; i < kFrames; i++) {
			const Q<31> mean = add_wrap(halve_floor(wide.out[2 * i]), halve_floor(wide.out[(2 * i) + 1]));
			expect(rig.out[i].raw()).to_equal(mean.raw());
		}
	});
	it("plays a stereo input on a mono-mic host into both sides of a stereo buffer", _ {
		Rig rig{OscType::InputStereo, false};
		rig.stereo_buffer = true;
		rig.render(kUnity);
		for (int32_t i = 0; i < kFrames; i++) {
			expect(rig.out[(2 * i)].raw()).to_equal(levelled(kLeft, i).raw());
			expect(rig.out[(2 * i) + 1].raw()).to_equal(levelled(kLeft, i).raw());
		}
	});
	it("shifts a stereo input on a mono-mic host into both sides of a stereo buffer", _ {
		Rig narrow{OscType::InputStereo, false};
		Rig rig{OscType::InputStereo, false};
		rig.stereo_buffer = true;
		for (int block = 0; block < 4; block++) {
			narrow.out.fill(Q<31>{});
			rig.out.fill(Q<31>{});
			narrow.render(kUnity * 2);
			rig.render(kUnity * 2);
		}
		expect(silent(std::span{narrow.out}.first(kFrames))).to_be_false();
		for (int32_t i = 0; i < kFrames; i++) {
			expect(rig.out[(2 * i)].raw()).to_equal(narrow.out[i].raw());
			expect(rig.out[(2 * i) + 1].raw()).to_equal(narrow.out[i].raw());
		}
	});
});
// clang-format on

DELUGE_SPEC(input_source_spec, input_source)
