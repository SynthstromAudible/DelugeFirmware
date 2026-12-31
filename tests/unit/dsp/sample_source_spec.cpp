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
// The sample source over a scripted port: the pitch and stretch it asks the port to play at (free, manual stretch,
// sequence sync in both modes), the late start, the resampling cache rule and the stereo-unison fold.

#include <array>
#include <cstdint>
#include <optional>
#include <span>

import deluge.instruments.classic.audio.backend;
import deluge.instruments.classic.audio.ports;
import deluge.instruments.classic.audio.sources;
import deluge.dsp.core;
import deluge.dsp.fixed.interpolation;
import deluge.dsp.fixed.sample_read;
import deluge.dsp.fixed.timestretch;
import deluge.synth.source;

#include "support/spec_main.h"
#include <cppspec.hpp>

namespace {
using Sample = deluge::instruments::classic::audio::sources::SampleSource;
using deluge::dsp::Q;
using deluge::dsp::fixed::sample_read::LoopType;
using deluge::instruments::classic::audio::ports::SamplePlaybackPort;
using deluge::synth::SourceRenderResult;

constexpr uint32_t kUnity = 1u << 24;
constexpr int32_t kFrames = 16;

/// What the source asked the port to render at.
struct Rendered {
	int32_t increment;
	int32_t ratio;
	int32_t interpolation;
	LoopType loop;
	int32_t num_samples;
};

/// What the source asked the port to cache at.
struct Cached {
	int32_t increment;
	int32_t ratio;
	LoopType loop;
};

/// A port whose answers are its fields, recording what it is asked. Its render adds 1000 + i into word i, so a fold of
/// it is visible.
class ScriptedPort final : public SamplePlaybackPort {
public:
	int32_t channels = 1;
	int32_t neutral = static_cast<int32_t>(kUnity);
	int32_t sample_frames = 44100;
	bool stretch_repeat = false;
	bool independent = false;
	int32_t amount = 0;
	uint32_t sync_ticks = 0;
	uint64_t tick_length = 0;
	int32_t lag = 0;
	int32_t rate = 44100;
	LoopType loop = LoopType::None;
	LoopPoints points{.start = 0, .end = 0};
	uint32_t pending = 0;
	int64_t synced_in = 0;
	bool first_done = false;
	LateStartOutcome late = LateStartOutcome::Ok;
	bool cache_ok = true;
	bool still = true;
	uint32_t drift_add = 0;

	std::optional<int64_t> late_asked;
	std::optional<Rendered> rendered;
	std::optional<Cached> cached;
	int note_ons = 0;
	int loop_end_offs = 0;
	int unassigns = 0;

	[[nodiscard]] int32_t num_channels() const override { return channels; }
	[[nodiscard]] int32_t sample_rate() const override { return rate; }
	[[nodiscard]] int32_t neutral_phase_increment() const override { return neutral; }
	[[nodiscard]] int32_t sample_length_at_system_sample_rate() const override { return sample_frames; }
	[[nodiscard]] bool is_stretch_repeat_mode() const override { return stretch_repeat; }
	[[nodiscard]] bool pitch_and_speed_independent() const override { return independent; }
	[[nodiscard]] int32_t time_stretch_amount() const override { return amount; }
	[[nodiscard]] uint32_t sequence_sync_length_ticks() const override { return sync_ticks; }
	[[nodiscard]] LoopType looping_type() const override { return loop; }
	[[nodiscard]] LoopPoints loop_points() const override { return points; }
	[[nodiscard]] uint64_t time_per_internal_tick_big() const override { return tick_length; }
	[[nodiscard]] int64_t synced_num_samples_in() const override { return synced_in; }
	[[nodiscard]] int32_t num_samples_lagging_behind_sync() const override {
		lag_reads_++;
		return lag;
	}
	[[nodiscard]] uint32_t adjust_pitch_to_correct_drift_from_sync(uint32_t phase_increment) const override {
		return phase_increment + drift_add;
	}
	[[nodiscard]] int32_t interpolation_buffer_size(uint32_t /*phase_increment*/) const override { return 2; }
	[[nodiscard]] uint32_t pending_samples_late() const override { return pending; }
	[[nodiscard]] bool done_first_render_yet() const override { return first_done; }
	[[nodiscard]] int32_t bytes_left_to_end() const override { return 0; }
	[[nodiscard]] int32_t bytes_per_frame() const override { return 2 * channels; }
	bool note_on(uint32_t /*samples_late*/, int32_t /*priority_rating*/) override {
		note_ons++;
		return true;
	}
	bool note_off_at_loop_end(int32_t /*priority_rating*/) override {
		loop_end_offs++;
		return false;
	}
	void unassign(bool /*deleting_song*/) override { unassigns++; }
	LateStartOutcome attempt_late_start(int64_t raw_samples_late, int32_t /*num_samples*/) override {
		late_asked = raw_samples_late;
		return late;
	}
	bool possibly_set_up_cache(int32_t phase_increment, int32_t time_stretch_ratio, int32_t /*priority_rating*/,
	                           LoopType looping_type) override {
		cached = Cached{.increment = phase_increment, .ratio = time_stretch_ratio, .loop = looping_type};
		return cache_ok;
	}
	bool render(Q<31>* buffer, int32_t num_samples, LoopType looping_type, int32_t phase_increment,
	            int32_t time_stretch_ratio, Q<31> /*source_amplitude*/, Q<31> /*amplitude_increment*/,
	            int32_t interpolation_buffer_size, int32_t /*priority_rating*/) override {
		rendered = Rendered{.increment = phase_increment,
		                    .ratio = time_stretch_ratio,
		                    .interpolation = interpolation_buffer_size,
		                    .loop = looping_type,
		                    .num_samples = num_samples};
		for (int32_t i = 0; i < num_samples * channels; i++) {
			buffer[i] = add_wrap(buffer[i], Q<31>::from_raw(1000 + i));
		}
		return still;
	}
	[[nodiscard]] int lag_reads_count() const { return lag_reads_; }

private:
	mutable int lag_reads_ = 0;
};

/// A sample voice-source over a scripted port, rendering 16 frames per block.
struct Rig {
	ScriptedPort port;
	Sample source{&port};
	std::array<Q<31>, kFrames * 2> out{};
	std::array<Q<31>, 256> scratch{};
	deluge::dsp::Q<30> pan_l = deluge::dsp::Q<30>::from_raw(1 << 30);
	deluge::dsp::Q<30> pan_r = deluge::dsp::Q<30>::from_raw(1 << 28);
	bool unison = false;
	bool porta = false;
	bool pitch_mod = false;
	uint32_t stored = 0; ///< the pre-modulation increment; 0 = the played one

	/// @brief Renders one block at @p increment (UQ8.24).
	SourceRenderResult render(uint32_t increment) {
		deluge::instruments::classic::audio::backend::SourceBlock block{};
		block.osc_buffer = out.data();
		block.num_samples = kFrames;
		block.stereo_buffer = unison;
		block.stereo_unison = unison;
		block.amplitude_l = pan_l;
		block.amplitude_r = pan_r;
		block.source_amplitude = Q<31>::from_raw(1 << 30);
		block.phase_increment = deluge::dsp::UQ<32>::from_raw(increment);
		block.stereo_scratch = scratch;
		block.sample.porta_envelope_pos = porta ? 0 : deluge::instruments::classic::audio::backend::kNoPorta;
		block.sample.phase_increment_stored_value = deluge::dsp::UQ<32>::from_raw(stored != 0 ? stored : increment);
		block.sample.pitch_mod_disallows_cache = pitch_mod;
		return source.render(block);
	}
	/// @brief Sets up a sequence sync of 10 ticks of 100 frames (a 1000-frame note) over @p frames of sample.
	void sync(int32_t frames) {
		port.sync_ticks = 10;
		port.tick_length = uint64_t{100} << 32;
		port.sample_frames = frames;
	}
};
} // namespace

// clang-format off
describe sample_source("the classic sample source", ${
	it("plays at the natural rate unstretched, with no interpolation chosen and no cache", _ {
		Rig rig;
		expect(rig.render(kUnity)).to_equal(SourceRenderResult::Active);
		expect(rig.port.rendered->increment).to_equal(static_cast<int32_t>(kUnity));
		expect(rig.port.rendered->ratio).to_equal(static_cast<int32_t>(kUnity));
		expect(rig.port.rendered->interpolation).to_equal(deluge::dsp::fixed::kInterpolationMaxNumSamples);
		expect(rig.port.cached.has_value()).to_be_false();
	});

	it("plays a pitch unstretched when pitch and speed go together, at the port's interpolation", _ {
		Rig rig;
		std::ignore = rig.render(kUnity * 2);
		expect(rig.port.rendered->increment).to_equal(static_cast<int32_t>(kUnity * 2));
		expect(rig.port.rendered->ratio).to_equal(static_cast<int32_t>(kUnity));
		expect(rig.port.rendered->interpolation).to_equal(2);
	});

	it("undoes a pitch with the stretch when pitch and speed are independent", _ {
		Rig rig;
		rig.port.independent = true;
		rig.port.first_done = true;
		std::ignore = rig.render(kUnity * 2);
		expect(rig.port.rendered->ratio).to_equal(1 << 23);
		std::ignore = rig.render(kUnity * 2);
		expect(rig.port.rendered->ratio).to_equal(1 << 23);
		std::ignore = rig.render(kUnity / 2);
		expect(rig.port.rendered->ratio).to_equal(1 << 25);
	});

	it("scales the stretch by the manual amount", _ {
		Rig rig;
		rig.port.amount = 12;
		std::ignore = rig.render(kUnity);
		expect(rig.port.rendered->ratio).to_equal(33554432); // the octave factor, 2^25
		rig.port.amount = -12;
		std::ignore = rig.render(kUnity);
		expect(rig.port.rendered->ratio).to_equal(8388608);
		rig.port.amount = 1;
		std::ignore = rig.render(kUnity);
		expect(rig.port.rendered->ratio).to_equal(17774841);
	});

	it("stretches a synced sample to the note when pitch and speed are independent", _ {
		Rig rig;
		rig.port.independent = true;
		rig.sync(2000);
		std::ignore = rig.render(kUnity);
		expect(rig.port.rendered->ratio).to_equal(33554432); // 2^24 * 2000 / 1000
		expect(rig.port.rendered->increment).to_equal(static_cast<int32_t>(kUnity));
		expect(rig.port.lag_reads_count()).to_equal(0);
	});

	it("leaves a synced sample unstretched while it is barely off and in time", _ {
		Rig rig;
		rig.port.independent = true;
		rig.sync(1050);
		rig.port.lag = -10;
		std::ignore = rig.render(kUnity);
		expect(rig.port.rendered->ratio).to_equal(static_cast<int32_t>(kUnity));
		expect(rig.port.lag_reads_count()).to_equal(1);
		rig.port.lag = 400; // past 44100 >> 7
		std::ignore = rig.render(kUnity);
		expect(rig.port.rendered->ratio).to_equal(17616076); // 2^24 * 1050 / 1000
	});

	it("undoes a manual pitch in a synced stretch", _ {
		Rig rig;
		rig.port.independent = true;
		rig.sync(2000);
		std::ignore = rig.render(kUnity * 2);
		expect(rig.port.rendered->ratio).to_equal(static_cast<int32_t>(kUnity)); // 2^25 * 2^24 / 2^25
		expect(rig.port.rendered->increment).to_equal(static_cast<int32_t>(kUnity * 2));
		expect(rig.port.lag_reads_count()).to_equal(0);
	});

	it("pitches a synced sample to the note when pitch and speed go together, correcting its drift", _ {
		Rig rig;
		rig.sync(2000);
		rig.port.drift_add = 5;
		std::ignore = rig.render(kUnity);
		expect(rig.port.rendered->increment).to_equal(33554437); // 2^24 * 2000 / 1000, nudged
		expect(rig.port.rendered->ratio).to_equal(static_cast<int32_t>(kUnity));
	});

	it("keeps a manual pitch over a synced pitch, stretching to undo it and correcting no drift", _ {
		Rig rig;
		rig.sync(2000);
		rig.port.drift_add = 5;
		std::ignore = rig.render(kUnity * 2);
		expect(rig.port.rendered->increment).to_equal(1 << 26); // 2^25 * 2000 / 1000
		expect(rig.port.rendered->ratio).to_equal(1 << 23);
	});

	it("ends a synced sample that would play more than 32 times too fast", _ {
		Rig rig;
		rig.sync(32 * 1000 + 32);
		expect(rig.render(kUnity)).to_equal(SourceRenderResult::Unassign);
		expect(rig.port.rendered.has_value()).to_be_false();
	});

	it("starts late at the synced position in stretch repeat mode, as the port allows", _ {
		Rig rig;
		rig.port.pending = 5;
		rig.port.stretch_repeat = true;
		rig.port.synced_in = 777;
		expect(rig.render(kUnity)).to_equal(SourceRenderResult::Active);
		expect(*rig.port.late_asked).to_equal(int64_t{777});
		rig.port.late = SamplePlaybackPort::LateStartOutcome::Wait;
		expect(rig.render(kUnity)).to_equal(SourceRenderResult::Skip);
		rig.port.late = SamplePlaybackPort::LateStartOutcome::Failure;
		expect(rig.render(kUnity)).to_equal(SourceRenderResult::Unassign);
	});

	it("starts late where the unmodulated pitch would be", _ {
		Rig rig;
		rig.port.pending = 100;
		rig.stored = kUnity * 2;
		std::ignore = rig.render(kUnity * 3); // vibrato: the played pitch is not the stored one
		expect(*rig.port.late_asked).to_equal(int64_t{200}); // (100 * 2^25 >> 24) * 2^24 >> 24
		rig.port.independent = true;
		std::ignore = rig.render(kUnity * 3);
		expect(*rig.port.late_asked).to_equal(int64_t{100}); // undone by a ratio of 2^23
		expect(rig.port.cached.has_value()).to_be_false();
	});

	it("sets up the cache on the first pitched block", _ {
		Rig rig;
		std::ignore = rig.render(kUnity * 2);
		expect(rig.port.cached->increment).to_equal(static_cast<int32_t>(kUnity * 2));
		expect(rig.port.cached->ratio).to_equal(static_cast<int32_t>(kUnity));
		expect(rig.port.cached->loop).to_equal(LoopType::None);
		rig.port.cache_ok = false;
		expect(rig.render(kUnity * 2)).to_equal(SourceRenderResult::Unassign);
	});

	it("leaves the cache alone for a loop under 2205 played frames, a pitch modulation or a glide", _ {
		Rig rig;
		rig.port.loop = LoopType::LowLevel;
		rig.port.points = {.start = 6000, .end = 2000}; // 4000 frames at twice the speed: 2000
		std::ignore = rig.render(kUnity * 2);
		expect(rig.port.cached.has_value()).to_be_false();
		rig.port.points = {.start = 0, .end = 10000};
		std::ignore = rig.render(kUnity * 2);
		expect(rig.port.cached->loop).to_equal(LoopType::LowLevel);
		Rig mod;
		mod.pitch_mod = true;
		std::ignore = mod.render(kUnity * 2);
		expect(mod.port.cached.has_value()).to_be_false();
		Rig glide;
		glide.porta = true;
		std::ignore = glide.render(kUnity * 2);
		expect(glide.port.cached.has_value()).to_be_false();
	});

	it("pans a mono sample's stereo-unison part across the frame", _ {
		Rig rig;
		rig.unison = true;
		rig.port.first_done = true;
		rig.scratch.fill(Q<31>::from_raw(0x5A5A'5A5A)); // a previous block's leavings, cleared before the render adds
		std::ignore = rig.render(kUnity);
		for (int32_t i = 0; i < kFrames; i++) {
			const deluge::dsp::StereoSample want = deluge::dsp::panned_mono(Q<31>::from_raw(1000 + i), rig.pan_l, rig.pan_r);
			expect(rig.out[(2 * i)].raw()).to_equal(want.l.raw());
			expect(rig.out[(2 * i) + 1].raw()).to_equal(want.r.raw());
		}
	});

	it("pans a stereo sample's stereo-unison part channel by channel", _ {
		Rig rig;
		rig.unison = true;
		rig.port.channels = 2;
		rig.port.first_done = true;
		rig.scratch.fill(Q<31>::from_raw(0x5A5A'5A5A));
		std::ignore = rig.render(kUnity);
		for (int32_t i = 0; i < kFrames; i++) {
			const deluge::dsp::StereoSample want = deluge::dsp::panned_stereo(
			    Q<31>::from_raw(1000 + (2 * i)), Q<31>::from_raw(1000 + (2 * i) + 1), rig.pan_l, rig.pan_r);
			expect(rig.out[(2 * i)].raw()).to_equal(want.l.raw());
			expect(rig.out[(2 * i) + 1].raw()).to_equal(want.r.raw());
		}
	});

	it("ends when the port's render ends, and forwards the note's life to the port", _ {
		Rig rig;
		rig.port.still = false;
		expect(rig.render(kUnity)).to_equal(SourceRenderResult::Unassign);
		expect(rig.source.note_on({.samples_late = 0})).to_be_true();
		expect(rig.port.note_ons).to_equal(1);
		expect(rig.source.release({.priority_rating = 0})).to_be_false();
		expect(rig.port.loop_end_offs).to_equal(1);
		rig.source.unassign(false);
		expect(rig.port.unassigns).to_equal(1);
		expect(rig.source.port()).to_equal(static_cast<SamplePlaybackPort*>(&rig.port));
	});

	it("clamps a manual time-stretch amount outside -48..48", _ {
		Rig rig;
		rig.port.amount = 60;
		std::ignore = rig.render(kUnity);
		expect(rig.port.rendered->ratio).to_equal(268435456); // the +48 factor, 2^28
		rig.port.amount = -60;
		std::ignore = rig.render(kUnity);
		expect(rig.port.rendered->ratio).to_equal(1048576); // the -48 factor, 2^20
	});

	it("saturates a synced stretch that undoes a deep manual pitch instead of wrapping it", _ {
		Rig rig;
		rig.port.independent = true;
		rig.sync(32000);
		std::ignore = rig.render(1u << 20); // 2^29 * 2^24 / 2^20 = 2^33
		expect(static_cast<uint32_t>(rig.port.rendered->ratio)).to_equal(UINT32_MAX);
	});

	it("saturates a synced pitch past 32 bits instead of wrapping it", _ {
		Rig rig;
		rig.sync(32000);
		std::ignore = rig.render(1u << 28); // 2^28 * 32000 / 1000 = 2^33
		expect(static_cast<uint32_t>(rig.port.rendered->increment)).to_equal(UINT32_MAX);
	});

	it("saturates a manual stretch of a saturated ratio instead of wrapping it", _ {
		Rig rig;
		rig.port.independent = true;
		rig.port.amount = 12;
		std::ignore = rig.render(1u << 15); // the undo saturates at 2^32 - 1; times 2 wraps
		expect(static_cast<uint32_t>(rig.port.rendered->ratio)).to_equal(UINT32_MAX);
	});

	it("sets up no cache at a rate too slow to move in a played frame", _ {
		for (const LoopType loop : {LoopType::LowLevel, LoopType::None}) {
			Rig rig;
			rig.port.amount = -48;
			rig.port.loop = loop;
			rig.port.points = {.start = 0, .end = 10000};
			expect(rig.render(15)).to_equal(SourceRenderResult::Active); // 15 x 2^20 >> 24 = 0 frames a played frame
			expect(rig.port.cached.has_value()).to_be_false();
		}
	});

	it("corrects a saturated synced pitch's drift from the largest pitch the correction reads", _ {
		Rig rig;
		rig.port.neutral = 1 << 28;
		rig.sync(32000);
		std::ignore = rig.render(1u << 28); // 2^28 * 32000 / 1000 = 2^33, at the natural pitch: its drift corrected
		expect(rig.port.rendered->increment).to_equal(INT32_MAX);
	});
});
// clang-format on

DELUGE_SPEC(sample_source_spec, sample_source)
