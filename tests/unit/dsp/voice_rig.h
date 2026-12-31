/*
 * Copyright © 2026 Synthstrom Audible Limited
 *
 * This file is part of The Synthstrom Audible Deluge Firmware.
 * Licensed under the GNU General Public License v3 or later; see LICENSE.
 */

// One synth::Voice on the host with everything it plays through, and the sound's settings the specs play it with.

#pragma once

#include "fake_voice_ports.h"
#include "instruments/classic/audio/matrix/matrix_block.h"
import deluge.instruments.classic.audio.backend;
import deluge.instruments.classic.audio.voicing;
#include "instruments/classic/audio/voice/voice.h"

#include "board_config.h" // SSI_TX_BUFFER_NUM_SAMPLES
#include "instruments/classic/audio/voice/voice_inputs.h"
#include "modulation/params/param.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdlib>
#include <limits>
import deluge.dsp.core;
import deluge.dsp.fixed.noise;
import deluge.synth.voice;
import deluge.instruments.classic.types;

namespace deluge::synth::test {

namespace params = deluge::modulation::params;
using namespace deluge::instruments::classic::types;
using namespace deluge::instruments::classic::audio::voicing;

constexpr int32_t kBlock = SSI_TX_BUFFER_NUM_SAMPLES;
constexpr int32_t kMin = std::numeric_limits<int32_t>::min();
constexpr int32_t kMax = std::numeric_limits<int32_t>::max();
/// A short release, a few thousand samples: the voice has a release stage.
constexpr int32_t kShortRelease = static_cast<int32_t>(0x84000000);

/// One voice with everything it plays through: its ports, noise stream, clock and the scratch a render takes.
struct Rig {
	std::array<std::array<FakeSamplePort, kNumSources>, kMaxNumVoicesUnison> samples{};
	FakeDxPort dx;
	FakeInputPort input;
	deluge::dsp::fixed::Cong noise{1};
	uint32_t clock_next{1};
	Voice voice;
	std::array<std::array<deluge::dsp::Q<31>, kBlock * 2>, 4> spare{};
	std::array<deluge::dsp::Q<31>, kBlock * 2> fade{};
	std::array<deluge::dsp::Q<31>, kBlock * 2> parallel{};
	std::array<deluge::dsp::Q<31>, kBlock + 4> sync{};
	std::array<deluge::dsp::Q<31>, kBlock * 2> out{};

	Rig() {
		for (int32_t u = 0; u < kMaxNumVoicesUnison; u++) {
			for (int32_t s = 0; s < kNumSources; s++) {
				voice.unison_parts[u].slots[s].bind({.sample = &samples[u][s], .input = &input});
			}
			voice.bind_dx7(u, &dx);
		}
	}

	VoiceClock clock() { return VoiceClock{&clock_next}; }
};

/// A sound's presets: one oscillator at full level through no filter, the amplitude envelope instant with full sustain
/// and @p release.
inline matrix::MatrixBlock presets(int32_t release) {
	matrix::MatrixBlock block{};
	block.preset_values.fill(deluge::dsp::Q<31>{});
	block.preset_values[params::LOCAL_OSC_A_VOLUME] = deluge::dsp::Q<31>::from_raw(kMax);
	block.preset_values[params::LOCAL_OSC_B_VOLUME] = deluge::dsp::Q<31>::from_raw(kMin);
	block.preset_values[params::LOCAL_NOISE_VOLUME] = deluge::dsp::Q<31>::from_raw(kMin);
	block.preset_values[params::LOCAL_VOLUME] = deluge::dsp::Q<31>::from_raw(0x4CCCCCA8);
	block.preset_values[params::LOCAL_ENV_0_ATTACK] = deluge::dsp::Q<31>::from_raw(kMin);
	block.preset_values[params::LOCAL_ENV_0_SUSTAIN] = deluge::dsp::Q<31>::from_raw(kMax);
	block.preset_values[params::LOCAL_ENV_0_RELEASE] = deluge::dsp::Q<31>::from_raw(release);
	block.preset_values[params::LOCAL_LPF_FREQ] = deluge::dsp::Q<31>::from_raw(kMax);
	block.preset_values[params::LOCAL_HPF_FREQ] = deluge::dsp::Q<31>::from_raw(kMin);
	block.preset_values[params::LOCAL_MODULATOR_0_VOLUME] = deluge::dsp::Q<31>::from_raw(0x40000000);
	block.preset_values[params::LOCAL_MODULATOR_1_VOLUME] = deluge::dsp::Q<31>::from_raw(kMin);
	return block;
}

inline NoteSetup note_setup(OscType osc, int32_t release = kShortRelease) {
	NoteSetup setup{};
	setup.sources[0] = {.osc_type = osc, .ever_active = true};
	setup.sources[1] = {.osc_type = OscType::Square, .ever_active = false};
	setup.attack_is_zero[0] = true;
	setup.modulator_audible = {true, false};
	setup.initial_patching = presets(release);
	return setup;
}

inline SoundConfig snapshot(SynthMode mode) {
	SoundConfig snap{};
	snap.engine.mode = mode;
	snap.engine.osc_retrigger_phase = {0, 0};
	snap.engine.modulators[0].retrigger_phase = 0;
	snap.engine.modulators[1].retrigger_phase = 0;
	return snap;
}

/// A sound's config and one block's values, as a voice renders from them.
struct RenderConfig {
	SoundConfig sound;
	instruments::classic::audio::backend::BlockValues values;
	bool stereo{}; ///< The sound renders in stereo (a DX7 then renders stereo when its unison spreads)
};

inline RenderConfig config(SynthMode mode, OscType osc) {
	RenderConfig cfg{.sound = snapshot(mode), .values = {}};
	cfg.sound.voicing.unison.level = deluge::dsp::Q<31>::from_raw(134217728);
	cfg.sound.sources[0].osc_type = osc;
	cfg.sound.sources[1].osc_type = OscType::Square;
	cfg.sound.sources[0].repeat_mode = SampleRepeatMode::Once;
	cfg.sound.sources[1].repeat_mode = SampleRepeatMode::Once;
	cfg.values.note_tails_allowed = true;
	cfg.values.source_ever_active = {true, false};
	cfg.values.source_active_currently = {true, false};
	cfg.values.portamento = kMin;
	cfg.values.bend_ranges = {2, 48};
	return cfg;
}

constexpr std::array<int16_t, kNumExpressionDimensions> kNoMpe{};

inline NoteOnEvent note(int32_t code) {
	return {.note_before_arp = code,
	        .note_after_arp = code,
	        .velocity = 100,
	        .reset_envelopes = true,
	        .midi_channel = 0,
	        .mpe = kNoMpe};
}

/// The note-off for a sound whose amplitude envelope sustains (its presets' sustain is full).
inline ReleaseInfo release(const RenderConfig& cfg) {
	return {.envelope_has_sustain = {true, false, false, false},
	        .note_tails_allowed = true,
	        .osc_types = {cfg.sound.sources[0].osc_type, cfg.sound.sources[1].osc_type},
	        .synth_mode = cfg.sound.engine.mode,
	        .num_unison = 1};
}

/// Renders one block. @return whether the voice still sounds; @p peak takes the block's loudest sample.
inline bool render_block(Rig& rig, const NoteSetup& setup, const RenderConfig& cfg, int64_t* peak = nullptr,
                         bool sample_can_auto_release = false) {
	rig.out.fill(deluge::dsp::Q<31>{});
	VoiceBlock block{.num_active_voices = 1, .clock = rig.clock()};
	block.sample_can_auto_release[0] = sample_can_auto_release;
	block.dx7_in_stereo = cfg.stereo && cfg.sound.voicing.unison_spread != 0 && cfg.sound.voicing.unison.count > 1;
	const bool alive = rig.voice.render(
	    setup.initial_patching, cfg.sound, cfg.values, block,
	    {
	        .buffer = rig.out.data(),
	        .num_samples = kBlock,
	        .sound_in_stereo = cfg.stereo,
	        .pitch_adjust = deluge::dsp::Q<24>::one(),
	        .spare_buffers = {rig.spare[0].data(), rig.spare[1].data(), rig.spare[2].data(), rig.spare[3].data()},
	        .filter_scratch = {.fade = rig.fade, .parallel = rig.parallel},
	        .sync_scratch = rig.sync,
	        .stereo_scratch = rig.spare[2],
	        .noise = &rig.noise,
	    });
	if (peak != nullptr) {
		*peak = 0;
		for (int32_t i = 0; i < kBlock; i++) {
			*peak = std::max<int64_t>(*peak, std::abs(static_cast<int64_t>(rig.out[i].raw())));
		}
	}
	return alive;
}

inline int32_t blocks_until_silent(Rig& rig, const NoteSetup& setup, const RenderConfig& cfg, int32_t limit) {
	int32_t blocks = 0;
	while (blocks < limit && render_block(rig, setup, cfg)) {
		blocks++;
	}
	return blocks;
}

} // namespace deluge::synth::test
