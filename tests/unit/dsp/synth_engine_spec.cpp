/*
 * Copyright © 2026 Synthstrom Audible Limited
 *
 * This file is part of The Synthstrom Audible Deluge Firmware.
 * Licensed under the GNU General Public License v3 or later; see LICENSE.
 */

// The L1 engines on the host: each engine family through a voice, a source and an engine written against the
// contracts alone, and a voice whose sound changes mode while it sounds.

import deluge.instruments.classic.audio.backend;
#include "instruments/classic/audio/voice/voice_inputs.h"
#include "modulation/params/param.h"
#include "voice_rig.h"

#include "instruments/classic/audio/engines/slot_engine.h"
import deluge.instruments.classic.audio.sources;

#include <algorithm>
#include <array>
#include <cstdint>
#include <memory>
#include <span>

#include "support/printers/fixed_point_printer.h"

#include "support/spec_main.h"
#include <cppspec.hpp>
import deluge.dsp.core;
import deluge.synth.engine;
import deluge.synth.source;
import deluge.instruments.classic.types;

using namespace deluge::synth;
using namespace deluge::instruments::classic::audio::voicing;
using namespace deluge::instruments::classic::audio::backend;
using namespace deluge::instruments::classic::audio::sources;

using namespace deluge::instruments::classic::types;
using namespace deluge::synth::test;

namespace {

/// A source no voice knows: it adds a constant level.
class DroneSource final : public Source {
public:
	explicit DroneSource(int32_t level) : level_{deluge::dsp::Q<31>::from_raw(level)} {}
	SourceRenderResult render(const SourceBlock& block) override {
		for (int32_t i = 0; i < block.num_samples; i++) {
			block.osc_buffer[i] = add_wrap(block.osc_buffer[i], level_);
		}
		renders++;
		return SourceRenderResult::Active;
	}
	int32_t renders = 0;

private:
	deluge::dsp::Q<31> level_;
};

/// An engine no voice knows, over the voice's slots: each active slot of each part plays its drone.
class DroneEngine final : public SlotEngine {
public:
	EngineRenderResult render(const EngineBlock& block) override {
		for (int32_t u = 0; u < block.config->voicing.unison.count; u++) {
			for (int32_t s = 0; s < kNumSources; s++) {
				if (block.parts[u].slots[s].active) {
					drones[s].render({.osc_buffer = block.osc_buffer, .num_samples = block.num_samples});
				}
			}
		}
		return {};
	}
	std::array<DroneSource, kNumSources> drones{DroneSource{1000}, DroneSource{20}};
};

/// An oscillator whose block is a constant: what it renders, and where, is plain to see.
class ConstantOscillator final : public OscillatorSource {
protected:
	void render_osc_block(const BlockControls& /*controls*/, const SourceBlock& /*block*/,
	                      std::span<deluge::dsp::Q<31>> out) override {
		for (deluge::dsp::Q<31>& sample : out) {
			sample = add_wrap(sample, deluge::dsp::Q<31>::from_raw(7));
		}
	}
};

/// The noise volume and osc 2's level for a two-source sound with noise.
NoteSetup two_sources_and_noise() {
	NoteSetup setup = note_setup(OscType::Saw);
	setup.sources[1] = {.osc_type = OscType::Square, .ever_active = true};
	setup.initial_patching.preset_values[params::LOCAL_OSC_B_VOLUME] = deluge::dsp::Q<31>::from_raw(0x40000000);
	setup.initial_patching.preset_values[params::LOCAL_NOISE_VOLUME] = deluge::dsp::Q<31>::from_raw(0x20000000);
	return setup;
}

RenderConfig two_source_config(SynthMode mode) {
	RenderConfig cfg = config(mode, OscType::Saw);
	cfg.sound.sources[0].osc_type = OscType::Saw;
	cfg.sound.sources[1].osc_type = OscType::Square;
	cfg.values.source_ever_active = {true, true};
	cfg.values.source_active_currently = {true, true};
	cfg.values.noise_volume_contains_something = true;
	return cfg;
}

/// Plays @p blocks blocks of a two-source note; @return the last block.
std::array<deluge::dsp::Q<31>, kBlock * 2> play(SynthMode mode, bool osc_sync, int32_t blocks) {
	auto rig = std::make_unique<Rig>();
	const NoteSetup setup = two_sources_and_noise();
	RenderConfig cfg = two_source_config(mode);
	cfg.values.doing_osc_sync = osc_sync;
	rig->voice.note_on(setup, snapshot(mode), note(60), rig->clock(), 1, rig->noise);
	for (int32_t i = 0; i < blocks; i++) {
		render_block(*rig, setup, cfg);
	}
	return rig->out;
}

bool any_sound(const std::array<deluge::dsp::Q<31>, kBlock * 2>& out) {
	for (int32_t i = 0; i < kBlock; i++) {
		if (out[i] != deluge::dsp::Q<31>{}) {
			return true;
		}
	}
	return false;
}

} // namespace

// clang-format off
describe synth_engine_spec_body("synth engines", ${
	context("the contracts", _{
		it("start the voice's slots for an engine and a source the voice does not know, and render them", _{
			auto rig = std::make_unique<Rig>();
			DroneEngine engine;
			const NoteSetup setup = note_setup(OscType::Saw);
			const SoundConfig snap = snapshot(SynthMode::Subtractive);
			const RenderConfig cfg = config(SynthMode::Subtractive, OscType::Saw);
			expect(engine.note_on({.parts = rig->voice.unison_parts, .setup = &setup, .config = &snap,
			                       .note_code = 60, .velocity = 100, .reset = true, .noise = &rig->noise}))
			    .to_be_true();
			expect(rig->voice.unison_parts[0].slots[0].active).to_be_true();
			expect(rig->voice.unison_parts[0].slots[1].active).to_be_false();

			std::array<deluge::dsp::Q<31>, kBlock> out{};
			engine.render({.osc_buffer = out.data(), .num_samples = kBlock, .parts = rig->voice.unison_parts, .config = &cfg.sound, .values = &cfg.values});
			expect(engine.drones[0].renders).to_equal(1);
			expect(engine.drones[1].renders).to_equal(0);
			expect(out[0].raw()).to_equal(1000);
		});

		it("render a stereo oscillator through the scratch it is given, a block's worth", _{
			constexpr int32_t kFrames = 64;
			const deluge::dsp::Q<31> sentinel = deluge::dsp::Q<31>::from_raw(0x5A5A5A5A);
			std::array<deluge::dsp::Q<31>, kBlock * 2> scratch{};
			scratch.fill(sentinel);
			std::array<deluge::dsp::Q<31>, kBlock * 2> out{};
			ConstantOscillator source;
			source.render({.osc_buffer = out.data(), .num_samples = kFrames, .stereo_buffer = true,
			               .stereo_scratch = scratch});

			std::array<deluge::dsp::Q<31>, kBlock * 2> expected{};
			expected.fill(sentinel);
			std::fill_n(expected.begin(), kFrames, deluge::dsp::Q<31>::from_raw(7));
			expect(scratch).to_equal(expected);
		});

		it("declare the hooks later engines need, and no engine here uses them", _{
			DroneEngine engine;
			DroneSource source{0};
			expect(engine.owns_envelope()).to_be_false();
			expect(engine.sound_stage()).to_be_null();
			expect(source.takes_input()).to_be_false();
		});
	});

	context("subtractive", _{
		it("mixes both sources and noise, the same each time", _{
			const auto first = play(SynthMode::Subtractive, false, 4);
			const auto second = play(SynthMode::Subtractive, false, 4);
			expect(any_sound(first)).to_be_true();
			expect(first).to_equal(second);
		});

		it("hard-syncs osc 2 to osc 1", _{
			expect(play(SynthMode::Subtractive, true, 4)).not_().to_equal(play(SynthMode::Subtractive, false, 4));
		});
	});

	context("ring-mod", _{
		it("multiplies the sources rather than mixing them", _{
			const auto ring_mod = play(SynthMode::Ringmod, false, 4);
			expect(any_sound(ring_mod)).to_be_true();
			expect(ring_mod).not_().to_equal(play(SynthMode::Subtractive, false, 4));
		});
	});

	context("FM", _{
		it("modulates its carriers with an audible modulator", _{
			auto modulated = std::make_unique<Rig>();
			auto plain = std::make_unique<Rig>();
			const NoteSetup with_modulator = note_setup(OscType::Sine);
			NoteSetup without = note_setup(OscType::Sine);
			without.initial_patching.preset_values[params::LOCAL_MODULATOR_0_VOLUME] = deluge::dsp::Q<31>::from_raw(kMin);
			without.modulator_audible = {false, false};
			const RenderConfig cfg = config(SynthMode::Fm, OscType::Sine);
			modulated->voice.note_on(with_modulator, snapshot(SynthMode::Fm), note(60), modulated->clock(), 1, modulated->noise);
			plain->voice.note_on(without, snapshot(SynthMode::Fm), note(60), plain->clock(), 1, plain->noise);
			for (int32_t i = 0; i < 4; i++) {
				render_block(*modulated, with_modulator, cfg);
				render_block(*plain, without, cfg);
			}
			expect(any_sound(plain->out)).to_be_true();
			expect(modulated->out).not_().to_equal(plain->out);
		});
	});

	context("a voice whose sound changes mode while it sounds", _{
		it("keeps sounding from subtractive to FM and back", _{
			auto rig = std::make_unique<Rig>();
			const NoteSetup setup = note_setup(OscType::Sine);
			rig->voice.note_on(setup, snapshot(SynthMode::Subtractive), note(60), rig->clock(), 1, rig->noise);
			int64_t peak = 0;
			render_block(*rig, setup, config(SynthMode::Subtractive, OscType::Sine));
			render_block(*rig, setup, config(SynthMode::Fm, OscType::Sine), &peak);
			expect(peak).to_be_greater_than(int64_t{0});
			render_block(*rig, setup, config(SynthMode::Subtractive, OscType::Sine), &peak);
			expect(peak).to_be_greater_than(int64_t{1} << 16);
		});

		it("renders a held FM voice turned subtractive without an oscillator, as silence", _{
			auto rig = std::make_unique<Rig>();
			const NoteSetup setup = note_setup(OscType::Saw);
			rig->voice.note_on(setup, snapshot(SynthMode::Fm), note(60), rig->clock(), 1, rig->noise);
			render_block(*rig, setup, config(SynthMode::Fm, OscType::Saw));
			int64_t peak = -1;
			expect(render_block(*rig, setup, config(SynthMode::Subtractive, OscType::Saw), &peak)).to_be_true();
			expect(peak).to_equal(int64_t{0});
		});
	});
});
// clang-format on

DELUGE_SPEC(synth_engine_spec, synth_engine_spec_body)
