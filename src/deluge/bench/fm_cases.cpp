/// @file
/// @brief The FM engine cases' rig, setup and blocks.
/// @details Each block is an FM voice's block as the voice renders it: engines::FMEngine::render into the rig's own
/// buffers (the shared ones are read-only outside cases.cpp), then the modulator levels stored for the next block.

#include "bench/cases.h"

import deluge.instruments.classic.audio.controls;
import deluge.instruments.classic.audio.engines;
import deluge.instruments.classic.audio.backend;
import deluge.instruments.classic.audio.voicing;
#include "instruments/classic/audio/voice/voice_inputs.h"

import std.compat;
import deluge.dsp.core;
import deluge.dsp.fixed.noise;
import deluge.instruments.classic.types;

namespace deluge::bench {

namespace {

using dsp::Q;

/// @brief The note each case holds.
constexpr int32_t kNote = 60;
constexpr uint8_t kVelocity = 100;
/// @brief The unison's detune, in cents across the parts, and its stereo spread.
constexpr int8_t kUnisonDetune = 8;
constexpr uint8_t kUnisonSpread = 50;

/// @brief The levels a held case keeps, and the pair a ramping case swaps between each block. The engine clips each
/// carrier's level (its volume times the overall amplitude) at 2^26, about 1/32: both carrier levels sit under it
/// (0.025 and 0.0125), so a ramping case's carriers really ramp.
constexpr Q<31> kCarrierVolume = dsp::q<31>(0.2);
constexpr Q<31> kCarrierVolumeAlt = dsp::q<31>(0.1);
constexpr Q<31> kModulatorVolume = dsp::q<31>(0.02);
constexpr Q<31> kModulatorVolumeAlt = dsp::q<31>(0.01);
constexpr Q<31> kOverallAmplitude = dsp::q<31>(0.125);
/// @brief Each operator's feedback when its case has feedback.
constexpr Q<31> kFeedback = dsp::q<31>(0.3);

struct FmRig {
	instruments::classic::audio::engines::FMEngine engine{};
	std::array<instruments::classic::audio::voicing::UnisonPart, instruments::classic::types::kMaxNumVoicesUnison>
	    parts{};
	instruments::classic::audio::voicing::SoundConfig config{};
	synth::NoteSetup setup{};
	instruments::classic::audio::controls::SourceLevels levels{};
	dsp::fixed::Cong noise{};
	bool swap = false; ///< A ramping case's levels are at their alternate values this block
	alignas(16) std::array<Q<31>, 2 * kMaxBlock> osc{};
	alignas(16) std::array<Q<31>, kMaxBlock> spare1{};
	alignas(16) std::array<Q<31>, kMaxBlock> spare2{};
	alignas(16) std::array<Q<31>, kMaxBlock> spare3{};
};

FmRig rig{};

std::span<instruments::classic::audio::voicing::UnisonPart> parts(const FmConfig& config) {
	return {rig.parts.data(), config.unison};
}

} // namespace

void FmCase::setup(std::size_t /*n*/) {
	instruments::classic::audio::voicing::SoundConfig& sound = rig.config;
	sound = instruments::classic::audio::voicing::SoundConfig{};
	sound.engine.mode = instruments::classic::types::SynthMode::Fm;
	sound.engine.modulator1_to_modulator0 = config_.chain;
	sound.voicing.unison = instruments::classic::audio::voicing::derive_unison(config_.unison, kUnisonDetune,
	                                                                           config_.stereo ? kUnisonSpread : 0);

	rig.setup = synth::NoteSetup{};
	for (synth::SourceSetup& source : rig.setup.sources) {
		source.ever_active = true; // FM renders sines whatever the type
	}
	rig.setup.modulator_audible = {config_.modulators >= 1, config_.modulators >= 2};

	for (instruments::classic::audio::voicing::UnisonPart& part : rig.parts) {
		for (instruments::classic::audio::sources::SourceSlot& slot : part.slots) {
			slot.osc_pos = {};
			slot.carrier_feedback = {};
		}
	}
	const instruments::classic::audio::backend::EngineNote note{.parts = parts(config_),
	                                                            .setup = &rig.setup,
	                                                            .config = &sound,
	                                                            .note_code = kNote,
	                                                            .velocity = kVelocity,
	                                                            .reset = true,
	                                                            .noise = &rig.noise};
	rig.engine.calculate_phase_increments(note);

	rig.engine.reset_levels();
	rig.levels = instruments::classic::audio::controls::SourceLevels{};
	rig.swap = false;
}

void FmCase::block(std::size_t n) {
	const bool alt = config_.ramp && rig.swap;
	rig.swap = !rig.swap;
	const Q<31> carrier_volume = alt ? kCarrierVolumeAlt : kCarrierVolume;
	const Q<31> modulator_volume = alt ? kModulatorVolumeAlt : kModulatorVolume;

	instruments::classic::audio::controls::FmControls controls{};
	controls.carrier_volume = {carrier_volume, carrier_volume};
	controls.carrier_pitch_adjust = {Q<24>::one(), Q<24>::one()};
	controls.carrier_feedback = {config_.carrier_fb ? kFeedback : Q<31>{}, config_.carrier_fb ? kFeedback : Q<31>{}};
	controls.modulator_volume = {config_.modulators >= 1 ? modulator_volume : Q<31>{},
	                             config_.modulators >= 2 ? modulator_volume : Q<31>{}};
	controls.modulator_pitch_adjust = {Q<24>::one(), Q<24>::one()};
	controls.modulator_feedback = {config_.modulator_fb ? kFeedback : Q<31>{},
	                               config_.modulator_fb ? kFeedback : Q<31>{}};
	controls.overall_osc_amplitude = kOverallAmplitude;
	controls.filter_gain = Q<28>::one();
	controls.overall_pitch_adjust = Q<24>::one();
	controls.stereo_unison = config_.stereo;

	const instruments::classic::audio::backend::EngineBlock block{
	    .osc_buffer = rig.osc.data(),
	    .num_samples = static_cast<int32_t>(n),
	    .parts = parts(config_),
	    .levels = &rig.levels,
	    .config = &rig.config,
	    .spare_buffers = {rig.osc.data(), rig.spare1.data(), rig.spare2.data(), rig.spare3.data()},
	    .noise = &rig.noise,
	    .controls = controls,
	};
	std::ignore = rig.engine.render(block);
	// The voice stores the modulator levels the next block ramps from
	rig.engine.set_levels(controls.modulator_volume);
}

} // namespace deluge::bench
