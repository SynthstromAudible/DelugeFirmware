/*
 * Copyright © 2014-2023 Synthstrom Audible Limited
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

#include "processing/sound/sound.h"
#include "definitions_cxx.hpp"
#include "dsp/dx/engine.h"
#include "dsp/keos/fastmath.h" // fm_sin_turns for KEOS's chorus LFO (sound.cpp's render)
#include "dsp/sound_output.h"
#include "dsp/stereo_width.h"
#include "gui/l10n/l10n.h"
#include "gui/ui/root_ui.h"
#include "gui/ui/sound_editor.h"
#include "gui/views/view.h"
#include "hid/buttons.h"
#include "hid/display/display.h"
#include "hid/led/indicator_leds.h"
#include "hid/matrix/matrix_driver.h"
#include "io/midi/midi_engine.h"
#include "memory/fast_allocator.h"
#include "memory/general_memory_allocator.h"
#include "model/action/action.h"
#include "model/action/action_logger.h"
#include "model/clip/instrument_clip.h"
#include "model/instrument/kit.h"
#include "model/model_stack.h"
#include "model/note/note_lock_playback.h"
#include "model/sample/sample.h"
#include "model/sample/sample_low_level_reader.h"
#include "model/settings/runtime_feature_settings.h"
#include "model/song/song.h"
#include "model/timeline_counter.h"
#include "model/voice/voice.h"
#include "model/voice/voice_note_locks_inline.h"
#include "model/voice/voice_sample.h"
#include "modulation/arpeggiator.h"
#include "modulation/envelope.h"
#include "modulation/params/param.h"
#include "modulation/params/param_manager.h"
#include "modulation/params/param_set.h"
#include "modulation/patch/patch_cable_set.h"
#include "modulation/patch/patcher.h"
#include "playback/playback_handler.h"
#include "processing/engines/audio_engine.h"
#include "processing/sound/effects_plan.h"
#include "processing/sound/sound_instrument.h"
#include "processing/sound/synth_mode_traits.h"
#include "storage/audio/audio_file_manager.h"
#include "storage/flash_storage.h"
#include "storage/multi_range/multi_wave_table_range.h"
#include "storage/multi_range/multisample_range.h"
#include "storage/multi_range/round_robin_serialization.h"
#include "storage/storage_manager.h"
#include "util/comparison.h"
#include "util/exceptions.h"
#include "util/firmware_version.h"
#include "util/functions.h"
#include "util/misc.h"
#include <algorithm>
#include <array>
#include <bits/ranges_algo.h>
#include <limits>
#include <ranges>

namespace params = deluge::modulation::params;

extern "C" {
#include "RZA1/mtu/mtu.h"
}

namespace {
struct ParamValue {
	int32_t param;
	int32_t value;
};

/// Envelopes 1 and 2 of the ADSR template, which a new synth gets too (setupAsNewSynth)
constexpr std::array<ParamValue, 8> kDefaultSynthEnvelopes{{
    {params::LOCAL_ENV_0_ATTACK, static_cast<int32_t>(0x80000000)},
    {params::LOCAL_ENV_0_DECAY, static_cast<int32_t>(0xE6666654)},
    {params::LOCAL_ENV_0_SUSTAIN, 0x7FFFFFFF},
    {params::LOCAL_ENV_0_RELEASE, static_cast<int32_t>(0x851EB851)},
    {params::LOCAL_ENV_1_ATTACK, static_cast<int32_t>(0xA3D70A37)},
    {params::LOCAL_ENV_1_DECAY, static_cast<int32_t>(0xA3D70A37)},
    {params::LOCAL_ENV_1_SUSTAIN, static_cast<int32_t>(0xFFFFFFE9)},
    {params::LOCAL_ENV_1_RELEASE, static_cast<int32_t>(0xE6666654)},
}};

/// The params a new kit row gets (setupAsSample), which the Sample template puts back
std::array<ParamValue, 7> sampleRowParams() {
	return {{
	    {params::LOCAL_OSC_B_VOLUME, std::numeric_limits<int32_t>::min()},
	    {params::LOCAL_ENV_0_ATTACK, getParamFromUserValue(params::LOCAL_ENV_0_ATTACK, 0)},
	    {params::LOCAL_ENV_0_DECAY, getParamFromUserValue(params::LOCAL_ENV_0_DECAY, 20)},
	    {params::LOCAL_ENV_0_SUSTAIN, getParamFromUserValue(params::LOCAL_ENV_0_SUSTAIN, 50)},
	    {params::LOCAL_ENV_0_RELEASE, getParamFromUserValue(params::LOCAL_ENV_0_RELEASE, 0)},
	    {params::LOCAL_LPF_RESONANCE, std::numeric_limits<int32_t>::min()},
	    {params::LOCAL_LPF_FREQ, std::numeric_limits<int32_t>::max()},
	}};
}

/// The params a new DX7 synth gets (setupAsBlankSynth), which the DX7 template puts back
std::array<ParamValue, 7> dxSynthParams() {
	return {{
	    {params::LOCAL_OSC_B_VOLUME, std::numeric_limits<int32_t>::min()},
	    {params::LOCAL_LPF_FREQ, std::numeric_limits<int32_t>::max()},
	    {params::LOCAL_LPF_RESONANCE, std::numeric_limits<int32_t>::min()},
	    {params::LOCAL_ENV_0_ATTACK, std::numeric_limits<int32_t>::min()},
	    {params::LOCAL_ENV_0_DECAY, getParamFromUserValue(params::LOCAL_ENV_0_DECAY, 20)},
	    {params::LOCAL_ENV_0_SUSTAIN, std::numeric_limits<int32_t>::max()},
	    {params::LOCAL_ENV_0_RELEASE, std::numeric_limits<int32_t>::max()}, // long: the DX7 has its own envelopes
	}};
}

// A new synth (setupAsNewSynth)
constexpr int8_t kNewSynthVelocityCable = 50; // user value
// Switching into the physical mode (setupPhysicalPatching): velocity to each exciter's hardness and brightness
constexpr int8_t kPhysicalVelocityCable = 12; // user value

// Sound templates, as user values (0 to 50)
constexpr int8_t kDrumTemplateEnv1Hold = 5;
constexpr int8_t kDrumTemplateEnv1Decay = 14;
constexpr int8_t kDrumTemplateEnv2Decay = 10;
constexpr int8_t kMpeTemplateSlewUp = 2;
constexpr int8_t kMpeTemplateSlewDown = 8;
constexpr int8_t kMpeTemplateEnv2Level = 25;
} // namespace

constexpr Patcher::Config kPatcherConfigForSound = {
    .firstParam = params::FIRST_GLOBAL,
    .firstNonVolumeParam = params::FIRST_GLOBAL_NON_VOLUME,
    .firstHybridParam = params::FIRST_GLOBAL_HYBRID,
    .firstExpParam = params::FIRST_GLOBAL_EXP,
    .endParams = params::kNumParams,
    .globality = GLOBALITY_GLOBAL,
};

PLACE_SDRAM_TEXT Sound::Sound() : patcher(kPatcherConfigForSound, globalSourceValues, paramFinalValues) {
	unpatchedParamKind_ = params::Kind::UNPATCHED_SOUND;

	oscRetriggerPhase.fill(0xFFFFFFFF);

	modFXType_ = ModFXType::NONE;

	lpfMode = FilterMode::TRANSISTOR_24DB; // Good for samples, I think

	postReverbVolumeLastTime = -1; // Special state to make it grab the actual value the first time it's rendered

	// LFO
	modKnobs[0][1].paramDescriptor.setToHaveParamOnly(params::GLOBAL_VOLUME_POST_FX);
	modKnobs[0][0].paramDescriptor.setToHaveParamOnly(params::LOCAL_PAN);

	modKnobs[1][1].paramDescriptor.setToHaveParamOnly(params::LOCAL_LPF_FREQ);
	modKnobs[1][0].paramDescriptor.setToHaveParamOnly(params::LOCAL_LPF_RESONANCE);

	modKnobs[2][1].paramDescriptor.setToHaveParamOnly(params::LOCAL_ENV_0_ATTACK);
	modKnobs[2][0].paramDescriptor.setToHaveParamOnly(params::LOCAL_ENV_0_RELEASE);

	modKnobs[3][1].paramDescriptor.setToHaveParamOnly(params::GLOBAL_DELAY_RATE);
	modKnobs[3][0].paramDescriptor.setToHaveParamOnly(params::GLOBAL_DELAY_FEEDBACK);

	modKnobs[4][0].paramDescriptor.setToHaveParamOnly(params::GLOBAL_REVERB_AMOUNT);

	modKnobs[5][1].paramDescriptor.setToHaveParamOnly(params::GLOBAL_LFO_FREQ_1);

	modKnobs[4][1].paramDescriptor.setToHaveParamAndSource(params::GLOBAL_VOLUME_POST_REVERB_SEND,
	                                                       PatchSource::SIDECHAIN);
	modKnobs[5][0].paramDescriptor.setToHaveParamAndSource(params::LOCAL_PITCH_ADJUST, PatchSource::LFO_GLOBAL_1);

	modKnobs[6][1].paramDescriptor.setToHaveParamOnly(params::UNPATCHED_START + params::UNPATCHED_STUTTER_RATE);
	modKnobs[6][0].paramDescriptor.setToHaveParamOnly(params::UNPATCHED_START + params::UNPATCHED_PORTAMENTO);

	modKnobs[7][1].paramDescriptor.setToHaveParamOnly(params::UNPATCHED_START
	                                                  + params::UNPATCHED_SAMPLE_RATE_REDUCTION);
	modKnobs[7][0].paramDescriptor.setToHaveParamOnly(params::UNPATCHED_START + params::UNPATCHED_BITCRUSHING);
	expressionSourcesChangedAtSynthLevel.reset();

	paramLPF.p = PARAM_LPF_OFF;

	doneReadingFromFile();
	AudioEngine::sounds.push_back(this);
}

PLACE_SDRAM_TEXT void Sound::initParams(ParamManager* paramManager) {

	ModControllableAudio::initParams(paramManager);

	UnpatchedParamSet* unpatchedParams = paramManager->getUnpatchedParamSet();
	unpatchedParams->kind = params::Kind::UNPATCHED_SOUND;

	unpatchedParams->params[params::UNPATCHED_PORTAMENTO].setCurrentValueBasicForSetup(-2147483648);

	PatchedParamSet* patchedParams = paramManager->getPatchedParamSet();
	patchedParams->params[params::LOCAL_VOLUME].setCurrentValueBasicForSetup(0);
	patchedParams->params[params::LOCAL_OSC_A_VOLUME].setCurrentValueBasicForSetup(2147483647);
	patchedParams->params[params::LOCAL_OSC_B_VOLUME].setCurrentValueBasicForSetup(2147483647);
	patchedParams->params[params::GLOBAL_VOLUME_POST_FX].setCurrentValueBasicForSetup(
	    getParamFromUserValue(params::GLOBAL_VOLUME_POST_FX, kDefaultSoundVolumeUserValue));
	patchedParams->params[params::GLOBAL_VOLUME_POST_REVERB_SEND].setCurrentValueBasicForSetup(0);
	patchedParams->params[params::LOCAL_FOLD].setCurrentValueBasicForSetup(-2147483648);
	patchedParams->params[params::LOCAL_HPF_RESONANCE].setCurrentValueBasicForSetup(-2147483648);
	patchedParams->params[params::LOCAL_HPF_FREQ].setCurrentValueBasicForSetup(-2147483648);
	patchedParams->params[params::LOCAL_HPF_MORPH].setCurrentValueBasicForSetup(-2147483648);
	patchedParams->params[params::LOCAL_LPF_MORPH].setCurrentValueBasicForSetup(-2147483648);
	patchedParams->params[params::LOCAL_PITCH_ADJUST].setCurrentValueBasicForSetup(0);
	patchedParams->params[params::GLOBAL_REVERB_AMOUNT].setCurrentValueBasicForSetup(-2147483648);
	patchedParams->params[params::GLOBAL_DELAY_RATE].setCurrentValueBasicForSetup(0);
	patchedParams->params[params::GLOBAL_ARP_RATE].setCurrentValueBasicForSetup(0);
	patchedParams->params[params::GLOBAL_DELAY_FEEDBACK].setCurrentValueBasicForSetup(-2147483648);
	patchedParams->params[params::LOCAL_CARRIER_0_FEEDBACK].setCurrentValueBasicForSetup(-2147483648);
	patchedParams->params[params::LOCAL_CARRIER_1_FEEDBACK].setCurrentValueBasicForSetup(-2147483648);
	patchedParams->params[params::LOCAL_MODULATOR_0_FEEDBACK].setCurrentValueBasicForSetup(-2147483648);
	patchedParams->params[params::LOCAL_MODULATOR_1_FEEDBACK].setCurrentValueBasicForSetup(-2147483648);
	patchedParams->params[params::LOCAL_MODULATOR_0_VOLUME].setCurrentValueBasicForSetup(-2147483648);
	patchedParams->params[params::LOCAL_MODULATOR_1_VOLUME].setCurrentValueBasicForSetup(-2147483648);
	patchedParams->params[params::LOCAL_OSC_A_PHASE_WIDTH].setCurrentValueBasicForSetup(0);
	patchedParams->params[params::LOCAL_OSC_B_PHASE_WIDTH].setCurrentValueBasicForSetup(0);
	patchedParams->params[params::LOCAL_MODULATOR_0_PHASE_WIDTH].setCurrentValueBasicForSetup(0);
	patchedParams->params[params::LOCAL_MODULATOR_1_PHASE_WIDTH].setCurrentValueBasicForSetup(0);
	patchedParams->params[params::LOCAL_ENV_1_ATTACK].setCurrentValueBasicForSetup(
	    getParamFromUserValue(params::LOCAL_ENV_1_ATTACK, 20));
	patchedParams->params[params::LOCAL_ENV_1_DECAY].setCurrentValueBasicForSetup(
	    getParamFromUserValue(params::LOCAL_ENV_1_DECAY, 20));
	patchedParams->params[params::LOCAL_ENV_1_SUSTAIN].setCurrentValueBasicForSetup(
	    getParamFromUserValue(params::LOCAL_ENV_1_SUSTAIN, 25));
	patchedParams->params[params::LOCAL_ENV_1_RELEASE].setCurrentValueBasicForSetup(
	    getParamFromUserValue(params::LOCAL_ENV_1_RELEASE, 20));
	patchedParams->params[params::LOCAL_LFO_LOCAL_FREQ_1].setCurrentValueBasicForSetup(0);
	patchedParams->params[params::GLOBAL_LFO_FREQ_1].setCurrentValueBasicForSetup(
	    getParamFromUserValue(params::GLOBAL_LFO_FREQ_1, 30));
	patchedParams->params[params::LOCAL_LFO_LOCAL_FREQ_2].setCurrentValueBasicForSetup(0);
	patchedParams->params[params::GLOBAL_LFO_FREQ_2].setCurrentValueBasicForSetup(
	    getParamFromUserValue(params::GLOBAL_LFO_FREQ_2, 30));
	patchedParams->params[params::LOCAL_PAN].setCurrentValueBasicForSetup(0);
	patchedParams->params[params::LOCAL_NOISE_VOLUME].setCurrentValueBasicForSetup(-2147483648);
	patchedParams->params[params::GLOBAL_MOD_FX_DEPTH].setCurrentValueBasicForSetup(0);
	patchedParams->params[params::GLOBAL_MOD_FX_RATE].setCurrentValueBasicForSetup(0);
	patchedParams->params[params::LOCAL_OSC_A_PITCH_ADJUST].setCurrentValueBasicForSetup(0);       // Don't change
	patchedParams->params[params::LOCAL_OSC_B_PITCH_ADJUST].setCurrentValueBasicForSetup(0);       // Don't change
	patchedParams->params[params::LOCAL_MODULATOR_0_PITCH_ADJUST].setCurrentValueBasicForSetup(0); // Don't change
	patchedParams->params[params::LOCAL_MODULATOR_1_PITCH_ADJUST].setCurrentValueBasicForSetup(0); // Don't change

	// SynthMode::KEOS (src/dsp/keos). Set explicitly so an unset param reads as knob 0, not knob-mid (AGENTS.md
	// §3.2): a fuller starting patch — a bright-ish shape at a moderate level with the sub (an octave down),
	// supersaw, air and width blended in through a mostly-open filter. These are harmless in the other modes,
	// which don't read them
	auto keosDefault = [patchedParams](params::ParamType p, int8_t userValue) {
		patchedParams->params[p].setCurrentValueBasicForSetup(getParamFromUserValue(p, userValue));
	};
	keosDefault(params::LOCAL_KEOS_SHAPE_A, 31);
	keosDefault(params::LOCAL_KEOS_LEVEL_A, 20);
	keosDefault(params::LOCAL_KEOS_SUB_LEVEL, 40);
	keosDefault(params::LOCAL_KEOS_SUB_OCTAVE, 25); // knob thirds: 0-16 = -2 oct, 17-33 = -1, 34-50 = 0; 25 = -1 octave
	keosDefault(params::LOCAL_KEOS_FILTER_TYPE, 0);
	keosDefault(params::LOCAL_KEOS_AIR_AMOUNT, 30);
	keosDefault(params::LOCAL_KEOS_AIR_TONE, 0);
	keosDefault(params::LOCAL_KEOS_FOLD_A, 0);
	keosDefault(params::LOCAL_KEOS_DRIVE_A, 0);
	keosDefault(params::LOCAL_KEOS_CUTOFF, 45); // mostly open
	keosDefault(params::LOCAL_KEOS_RESONANCE, 0);
	keosDefault(params::LOCAL_KEOS_SUB_SHAPE, 0);
	keosDefault(params::LOCAL_KEOS_KEY_FOLLOW, 30);
	keosDefault(params::LOCAL_KEOS_OCTAVE, 25); // the osc is always audible: centre = 0 octaves = today's pitch
	keosDefault(params::LOCAL_KEOS_WIDTH, 40);  // default on: every patch loads fuller; 0 = today's exact sound
	keosDefault(params::LOCAL_KEOS_SUPERSAW,
	            25);                            // on by default: the 6 side saws thicken the core; knob 0 = dry bypass
	keosDefault(params::LOCAL_KEOS_SPREAD, 35); // side-saw detune + stereo pan; 25 = centre, 35 = a wider image
	keosDefault(params::GLOBAL_KEOS_LIMITER, 11); // the limiter starts at about -6 dBFS: headroom for the FX (sound.cpp
	                                              // maps 0..2^30 onto -1..-25 dBFS, knob 0 bypassing it)
	keosDefault(params::GLOBAL_KEOS_CHORUS, 0); // off by default: knob 0 bypasses, so existing patches render unchanged
	keosDefault(params::GLOBAL_KEOS_DELAY, 26); // just off centre (25 = no delay): a hint of Haas stereo width
}

void Sound::setupSampleRowModes() {
	using deluge::modulation::EnvelopeMode;
	polyphonic = PolyphonyMode::AUTO;
	// Nothing colours the sample until you ask for it
	lpfMode = FilterMode::OFF;
	hpfMode = FilterMode::OFF;
	// Plays at full level while held and stops on release, with no decay stage to set up
	envelopeConfig[0] = {.mode = EnvelopeMode::AR};
	envelopeConfig[1] = {.mode = EnvelopeMode::AR};
	modKnobs[6][0].paramDescriptor.setToHaveParamOnly(params::LOCAL_PITCH_ADJUST);
}

void Sound::setupAsSample(ParamManagerForTimeline* paramManager) {
	setupSampleRowModes();

	sources[0].oscType = OscType::SAMPLE;
	sources[1].oscType = OscType::SAMPLE;

	PatchedParamSet* patchedParams = paramManager->getPatchedParamSet();
	for (auto [p, value] : sampleRowParams()) {
		patchedParams->params[p].setCurrentValueBasicForSetup(value);
	}

	// Velocity to volume only: no pressure or Y cables
	paramManager->getPatchCableSet()->numPatchCables = 1;
	paramManager->getPatchCableSet()->patchCables[0].setup(
	    PatchSource::VELOCITY, params::LOCAL_VOLUME,
	    getParamFromUserValue(params::PATCH_CABLE, kSampleDrumVelocityCableUserValue));
	// Its amount is in the old maths, so it sounds the same if the default polarity is unipolar
	paramManager->getPatchCableSet()->markUnipolarAsLegacy(0);
	paramManager->getPatchCableSet()->convertLegacyUnipolarCables(*paramManager, kMaxSequenceLength);

	doneReadingFromFile();
}

void Sound::setupAsNewSynth(ParamManager* paramManager) {
	// A plain saw through the ladder filter, fully open
	sources[0].oscType = OscType::SAW;

	PatchedParamSet* patchedParams = paramManager->getPatchedParamSet();
	patchedParams->params[params::LOCAL_OSC_B_VOLUME].setCurrentValueBasicForSetup(std::numeric_limits<int32_t>::min());
	patchedParams->params[params::LOCAL_LPF_FREQ].setCurrentValueBasicForSetup(std::numeric_limits<int32_t>::max());
	patchedParams->params[params::LOCAL_LPF_RESONANCE].setCurrentValueBasicForSetup(
	    std::numeric_limits<int32_t>::min());

	// Everything else is the ADSR template: its envelopes and expression cables, plus velocity to volume
	for (auto [p, value] : kDefaultSynthEnvelopes) {
		patchedParams->params[p].setCurrentValueBasicForSetup(value);
	}
	PatchCableSet* patchCableSet = paramManager->getPatchCableSet();
	patchCableSet->numPatchCables = 1;
	patchCableSet->patchCables[0].setup(PatchSource::VELOCITY, params::LOCAL_VOLUME,
	                                    getParamFromUserValue(params::PATCH_CABLE, kNewSynthVelocityCable));
	patchCableSet->markUnipolarAsLegacy(0); // converted along with the expression cables
	setupDefaultExpressionPatching(paramManager);

	doneReadingFromFile();
}

void Sound::possiblySetupDefaultExpressionPatching(ParamManager* paramManager) {

	if (song_firmware_version < FirmwareVersion::official({4, 0, 0, "beta"})) {

		if (!paramManager->getPatchCableSet()->isSourcePatchedToSomethingManuallyCheckCables(PatchSource::AFTERTOUCH)
		    && !paramManager->getPatchCableSet()->isSourcePatchedToSomethingManuallyCheckCables(PatchSource::X)
		    && !paramManager->getPatchCableSet()->isSourcePatchedToSomethingManuallyCheckCables(PatchSource::Y)) {

			setupDefaultExpressionPatching(paramManager);
		}
	}
}

void Sound::setupDefaultExpressionPatching(ParamManager* paramManager) {
	PatchCableSet* patchCableSet = paramManager->getPatchCableSet();
	int32_t firstNewCable = patchCableSet->numPatchCables;
	for (auto [source, p, userAmount] : deluge::defaultExpressionCables(synthMode)) {
		if (patchCableSet->numPatchCables >= kMaxNumPatchCables) {
			display->displayError(Error::TOO_MANY_PATCH_CABLES);
			break;
		}
		patchCableSet->patchCables[patchCableSet->numPatchCables++].setup(
		    source, p, getParamFromUserValue(params::PATCH_CABLE, userAmount));
	}
	// The amounts are in the old maths: pressure to volume at 33 sounds the same as it always has at the default level
	patchCableSet->markUnipolarAsLegacy(firstNewCable);
	patchCableSet->convertLegacyUnipolarCables(*paramManager, kMaxSequenceLength);
}

void Sound::setupAsBlankSynth(ParamManager* paramManager, bool is_dx) {
	if (!is_dx) {
		setupAsNewSynth(paramManager);
		return;
	}

	PatchedParamSet* patchedParams = paramManager->getPatchedParamSet();
	for (auto [p, value] : dxSynthParams()) {
		patchedParams->params[p].setCurrentValueBasicForSetup(value);
	}
	sources[0].oscType = OscType::DX7;
	sources[0].ensureDxPatch(); // initializes DX engine if this is the first dx7patch
	// velocity is forwarded to dx7 engine, don't do master volume
	paramManager->getPatchCableSet()->numPatchCables = 0;

	setupDefaultExpressionPatching(paramManager);

	doneReadingFromFile();
}

ModFXType Sound::getModFXType() {
	return modFXType_;
}

// Returns false if not enough ram
bool Sound::setModFXType(ModFXType newType) {

	if (util::one_of(newType, {ModFXType::FLANGER, ModFXType::CHORUS, ModFXType::WARBLE, ModFXType::DIMENSION})) {
		modfx.setupBuffer();
		disableGrain();
		disableTrio();
	}
	else if (newType == ModFXType::GRAIN) {
		enableGrain();
		modfx.disableBuffer();
		disableTrio();
	}
	else if (newType == ModFXType::TRIO) {
		const bool allocated = enableTrio();
		modfx.disableBuffer();
		disableGrain();
		// Out of memory: still the trio (processFX tries again while sound comes in), but say so
		modFXType_ = newType;
		return allocated;
	}
	else {
		modfx.disableBuffer();
		disableGrain();
		disableTrio();
	}

	modFXType_ = newType;
	return true;
}

void Sound::patchedParamPresetValueChanged(uint8_t p, ModelStackWithSoundFlags* modelStack, int32_t oldValue,
                                           int32_t newValue) {

	recalculatePatchingToParam(p, (ParamManagerForTimeline*)modelStack->paramManager);

	// If we just enabled an oscillator, we need to calculate voices' phase increments
	if (oldValue == -2147483648 && newValue != -2147483648) {

		// This will make inactive any voiceSources which currently have no volume. Ideally we'd only tell it to do the
		// consideration for the oscillator in question, but oh well

		switch (p) {
		case params::LOCAL_OSC_A_VOLUME:
		case params::LOCAL_OSC_B_VOLUME:
		case params::LOCAL_MODULATOR_0_VOLUME:
		case params::LOCAL_MODULATOR_1_VOLUME:
			recalculateAllVoicePhaseIncrements(modelStack);
		}
	}
}

void Sound::recalculatePatchingToParam(uint8_t p, ParamManagerForTimeline* paramManager) {

	Destination* destination = paramManager->getPatchCableSet()->getDestinationForParam(p);
	if (destination != nullptr) {
		// Pretend those sources have changed, and the param will update - for
		// each Voice too if local.
		sourcesChanged |= destination->sources;
		return;
	}

	// Otherwise, if nothing patched there...

	// Whether global...
	if (p >= params::FIRST_GLOBAL) {
		patcher.recalculateFinalValueForParamWithNoCables(p, *this, *paramManager);
		return;
	}

	// Or local (do to each voice)...
	for (ActiveVoice& voice : voices_) {
		voice->patcher.recalculateFinalValueForParamWithNoCables(p, *this, *paramManager);
	}
}

#define ENSURE_PARAM_MANAGER_EXISTS                                                                                    \
	if (!paramManager->containsAnyMainParamCollections()) {                                                            \
		Error error = createParamManagerForLoading(paramManager);                                                      \
		if (error != Error::NONE)                                                                                      \
			return error;                                                                                              \
	}                                                                                                                  \
	ParamCollectionSummary* unpatchedParamsSummary = paramManager->getUnpatchedParamSetSummary();                      \
	UnpatchedParamSet* unpatchedParams = (UnpatchedParamSet*)unpatchedParamsSummary->paramCollection;                  \
	ParamCollectionSummary* patchedParamsSummary = paramManager->getPatchedParamSetSummary();                          \
	PatchedParamSet* patchedParams = (PatchedParamSet*)patchedParamsSummary->paramCollection;

// paramManager only required for old old song files, or for presets (because you'd be wanting to extract the
// defaultParams into it). arpSettings optional - no need if you're loading a new V2.0 song where Instruments are all
// separate from Clips and won't store any arp stuff.
namespace {
// Tags for the community envelope settings (mode and curve). Written at sound level, unlike the ADSR params, which
// belong to the param manager.
constexpr std::array<char const*, kNumEnvelopes> kEnvelopeSettingsTags = {"envelope1Settings", "envelope2Settings",
                                                                          "envelope3Settings", "envelope4Settings"};

int32_t envelopeSettingsTagIndex(char const* tagName) {
	for (int32_t e = 0; e < kNumEnvelopes; e++) {
		if (!strcmp(tagName, kEnvelopeSettingsTags[e])) {
			return e;
		}
	}
	return -1;
}

/// SynthMode::KEOS's params and their file tag names — the single source of truth shared by the two read sites
/// (readKeosParamTagFromFile below, for sound files and for clip/preset params) and the write loop in
/// writeParamsToFile(), so a tag name and its param id can't drift apart. Tag names match paramNameForFile().
struct KeosTagParam {
	char const* tag;
	int32_t param;
};
constexpr KeosTagParam kKeosTagParams[] = {
    {"keosShapeA", params::LOCAL_KEOS_SHAPE_A},
    {"keosLevelA", params::LOCAL_KEOS_LEVEL_A},
    {"keosSubShape", params::LOCAL_KEOS_SUB_SHAPE},
    {"keosKeyFollow", params::LOCAL_KEOS_KEY_FOLLOW},
    {"keosSubLevel", params::LOCAL_KEOS_SUB_LEVEL},
    {"keosSubOctave", params::LOCAL_KEOS_SUB_OCTAVE},
    {"keosFilterType", params::LOCAL_KEOS_FILTER_TYPE},
    {"keosAirAmount", params::LOCAL_KEOS_AIR_AMOUNT},
    {"keosAirTone", params::LOCAL_KEOS_AIR_TONE},
    {"keosFoldA", params::LOCAL_KEOS_FOLD_A},
    {"keosDriveA", params::LOCAL_KEOS_DRIVE_A},
    {"keosCutoff", params::LOCAL_KEOS_CUTOFF},
    {"keosResonance", params::LOCAL_KEOS_RESONANCE},
    {"keosOctave", params::LOCAL_KEOS_OCTAVE},
    {"keosWidth", params::LOCAL_KEOS_WIDTH},
    {"keosSupersaw", params::LOCAL_KEOS_SUPERSAW},
    {"keosSpread", params::LOCAL_KEOS_SPREAD},
    {"keosLimiter", params::GLOBAL_KEOS_LIMITER},
    {"keosChorus", params::GLOBAL_KEOS_CHORUS},
    {"keosDelay", params::GLOBAL_KEOS_DELAY},
};

/// Reads one of SynthMode::KEOS's params from its flat tag, dispatching on the table above. Returns false (having
/// consumed nothing) if tagName isn't one of them, so the caller treats the tag as unused.
bool readKeosParamTagFromFile(Deserializer& reader, char const* tagName, PatchedParamSet* patchedParams,
                              ParamCollectionSummary* patchedParamsSummary, int32_t readAutomationUpToPos) {
	for (auto& kp : kKeosTagParams) {
		if (!strcmp(tagName, kp.tag)) {
			patchedParams->readParam(reader, patchedParamsSummary, kp.param, readAutomationUpToPos);
			reader.exitTag(kp.tag);
			return true;
		}
	}
	return false;
}
} // namespace

namespace {
struct LFOParams {
	PatchSource source;
	params::ParamType rate;
};
// By LFO_ID
constexpr std::array<LFOParams, LFO_COUNT> kLFOParams{{
    {PatchSource::LFO_GLOBAL_1, params::GLOBAL_LFO_FREQ_1},
    {PatchSource::LFO_LOCAL_1, params::LOCAL_LFO_LOCAL_FREQ_1},
    {PatchSource::LFO_GLOBAL_2, params::GLOBAL_LFO_FREQ_2},
    {PatchSource::LFO_LOCAL_2, params::LOCAL_LFO_LOCAL_FREQ_2},
}};
} // namespace

PLACE_SDRAM_TEXT std::array<double, LFO_COUNT> Sound::legacyWarbleScales(std::span<const int32_t, LFO_COUNT> rateKnobs,
                                                                         uint32_t tickInverse) const {
	std::array<double, LFO_COUNT> scales{};
	for (int32_t lfo = 0; lfo < LFO_COUNT; lfo++) {
		if ((legacyConversions & (1 << lfo)) == 0) {
			scales[lfo] = 1.0;
			continue;
		}
		const LFOConfig& config = lfoConfig[lfo];
		const params::ParamType p = kLFOParams[lfo].rate;
		const uint32_t phaseIncrement =
		    config.syncLevel == SYNC_LEVEL_NONE
		        ? getFinalParameterValueExp(paramNeutralValues[p],
		                                    multiply_32x32_rshift32(rateKnobs[lfo], paramRanges[p]))
		        : syncedLFOPhaseIncrement(config, tickInverse);
		scales[lfo] = deluge::modulation::warble::depthScale(phaseIncrement);
	}
	return scales;
}

PLACE_SDRAM_TEXT void Sound::convertLegacyParams(ParamManager& paramManager, uint32_t tickInverse,
                                                 int32_t effectiveLength) {
	// All the scales before any scaling, which can move another LFO's rate knob. An automated rate counts at its value
	// when loaded
	std::array<int32_t, LFO_COUNT> rateKnobs{};
	for (int32_t lfo = 0; lfo < LFO_COUNT; lfo++) {
		rateKnobs[lfo] = paramManager.getPatchedParamSet()->params[kLFOParams[lfo].rate].getCurrentValue();
	}
	const std::array<double, LFO_COUNT> scales = legacyWarbleScales(rateKnobs, tickInverse);
	for (int32_t lfo = 0; lfo < LFO_COUNT; lfo++) {
		if (scales[lfo] != 1.0) {
			paramManager.getPatchCableSet()->scaleWarbleDepths(kLFOParams[lfo].source, scales[lfo], paramManager,
			                                                   effectiveLength);
		}
	}
	ModControllableAudio::convertLegacyParams(paramManager, tickInverse, effectiveLength);
}

PLACE_SDRAM_TEXT void Sound::convertLegacyPresets(uint32_t tickInverse) {
	std::array<int32_t, LFO_COUNT> rateKnobs{};
	for (int32_t lfo = 0; lfo < LFO_COUNT; lfo++) {
		rateKnobs[lfo] = getPresetValue(params::Kind::PATCHED, kLFOParams[lfo].rate);
	}
	const std::array<double, LFO_COUNT> scales = legacyWarbleScales(rateKnobs, tickInverse);
	for (int32_t lfo = 0; lfo < LFO_COUNT; lfo++) {
		if (scales[lfo] != 1.0) {
			scalePresetWarbleDepths(kLFOParams[lfo].source, scales[lfo]);
		}
	}
	ModControllableAudio::convertLegacyPresets(tickInverse);
}

PLACE_SDRAM_TEXT void Sound::markLegacyWarble(LFO_ID lfoId, int32_t warbleVersion) {
	const uint8_t bit = 1 << lfoId;
	if (lfoConfig[lfoId].waveType == LFOType::WARBLER && warbleVersion < kWarbleVersion) {
		legacyConversions |= bit;
	}
	else {
		legacyConversions &= ~bit;
	}
}

Error Sound::readTagFromFileOrError(Deserializer& reader, char const* tagName, ParamManagerForTimeline* paramManager,
                                    int32_t readAutomationUpToPos, ArpeggiatorSettings* arpSettings, Song* song) {

	if (!strcmp(tagName, "osc1")) {
		reader.match('{');
		Error error = readSourceFromFile(reader, 0, paramManager, readAutomationUpToPos);
		if (error != Error::NONE) {
			return error;
		}
		reader.exitTag("osc1", true);
	}

	else if (!strcmp(tagName, "osc2")) {
		reader.match('{');
		Error error = readSourceFromFile(reader, 1, paramManager, readAutomationUpToPos);
		if (error != Error::NONE) {
			return error;
		}
		reader.exitTag("osc2", true);
	}

	else if (!strcmp(tagName, "mode")) {
		char const* contents = reader.readTagOrAttributeValue();
		if (synthMode != SynthMode::RINGMOD) { // Compatibility with old XML files
			writeSynthMode(stringToSynthMode(contents));
		}
		// Uart::print("synth mode set to: ");
		// Uart::println(synthMode);
		reader.exitTag("mode");
	}

	// Backwards-compatible reading of old-style oscs, from pre-mid-2016 files
	else if (!strcmp(tagName, "oscillatorA")) {
		reader.match('{');
		while (*(tagName = reader.readNextTagOrAttributeName())) {

			if (!strcmp(tagName, "type")) {
				sources[0].oscType = stringToOscType(reader.readTagOrAttributeValue());
				reader.exitTag("type");
			}
			else if (!strcmp(tagName, "volume")) {
				ENSURE_PARAM_MANAGER_EXISTS
				patchedParams->readParam(reader, patchedParamsSummary, params::LOCAL_OSC_A_VOLUME,
				                         readAutomationUpToPos);
				reader.exitTag("volume");
			}
			else if (!strcmp(tagName, "phaseWidth")) {
				ENSURE_PARAM_MANAGER_EXISTS
				patchedParams->readParam(reader, patchedParamsSummary, params::LOCAL_OSC_A_PHASE_WIDTH,
				                         readAutomationUpToPos);
				reader.exitTag("phaseWidth");
			}
			else if (!strcmp(tagName, "note")) {
				int32_t presetNote = std::clamp<int32_t>(reader.readTagOrAttributeValueInt(), 1, 127);

				sources[0].transpose += presetNote - 60;
				sources[1].transpose += presetNote - 60;
				modulatorTranspose[0] += presetNote - 60;
				modulatorTranspose[1] += presetNote - 60;
				reader.exitTag("note");
			}
			else {
				reader.exitTag(tagName);
			}
		}
		reader.exitTag("oscillatorA", true);
	}

	else if (!strcmp(tagName, "oscillatorB")) {
		reader.match('{');
		while (*(tagName = reader.readNextTagOrAttributeName())) {
			if (!strcmp(tagName, "type")) {
				sources[1].oscType = stringToOscType(reader.readTagOrAttributeValue());
				reader.exitTag("type");
			}
			else if (!strcmp(tagName, "volume")) {
				ENSURE_PARAM_MANAGER_EXISTS
				patchedParams->readParam(reader, patchedParamsSummary, params::LOCAL_OSC_B_VOLUME,
				                         readAutomationUpToPos);
				reader.exitTag("volume");
			}
			else if (!strcmp(tagName, "phaseWidth")) {
				ENSURE_PARAM_MANAGER_EXISTS
				patchedParams->readParam(reader, patchedParamsSummary, params::LOCAL_OSC_B_PHASE_WIDTH,
				                         readAutomationUpToPos);
				// setParamPresetValue(params::LOCAL_OSC_B_PHASE_WIDTH, stringToInt(reader.readTagContents()) <<
				// 1); // Special case - pw values are stored at half size in file
				reader.exitTag("phaseWidth");
			}
			else if (!strcmp(tagName, "transpose")) {
				sources[1].transpose += reader.readTagOrAttributeValueInt();
				reader.exitTag("transpose");
			}
			else if (!strcmp(tagName, "cents")) {
				sources[1].cents = reader.readTagOrAttributeValueInt();
				reader.exitTag("cents");
			}
			else {
				reader.exitTag(tagName);
			}
		}
		reader.exitTag("oscillatorB", true);
	}

	else if (!strcmp(tagName, "modulator1")) {
		reader.match('{');
		while (*(tagName = reader.readNextTagOrAttributeName())) {
			if (!strcmp(tagName, "volume")) {
				ENSURE_PARAM_MANAGER_EXISTS
				patchedParams->readParam(reader, patchedParamsSummary, params::LOCAL_MODULATOR_0_VOLUME,
				                         readAutomationUpToPos);
				reader.exitTag("volume");
			}
			else if (!strcmp(tagName, "transpose")) {
				modulatorTranspose[0] += reader.readTagOrAttributeValueInt();
				reader.exitTag("transpose");
			}
			else if (!strcmp(tagName, "cents")) {
				modulatorCents[0] = reader.readTagOrAttributeValueInt();
				reader.exitTag("cents");
			}
			else if (!strcmp(tagName, "retrigPhase")) {
				modulatorRetriggerPhase[0] = reader.readTagOrAttributeValueInt();
				reader.exitTag("retrigPhase");
			}
			else if (!strcmp(tagName, "warp")) {
				analogWarpTypes[0] = stringToWarpType(reader.readTagOrAttributeValue());
				reader.exitTag("warp");
			}
			else if (!strcmp(tagName, "ratio")) {
				analogWarpRatios[0] = reader.readTagOrAttributeValueInt();
				reader.exitTag("ratio");
			}
			else if (!strcmp(tagName, "detune")) {
				analogWarpDetunes[0] = std::clamp(reader.readTagOrAttributeValueInt(), -kMaxWarpDetune, kMaxWarpDetune);
				reader.exitTag("detune");
			}
			else {
				reader.exitTag(tagName);
			}
		}
		reader.exitTag("modulator1", true);
	}

	else if (!strcmp(tagName, "modulator2")) {
		reader.match('{');
		while (*(tagName = reader.readNextTagOrAttributeName())) {
			if (!strcmp(tagName, "volume")) {
				ENSURE_PARAM_MANAGER_EXISTS
				patchedParams->readParam(reader, patchedParamsSummary, params::LOCAL_MODULATOR_1_VOLUME,
				                         readAutomationUpToPos);
				reader.exitTag("volume");
			}
			else if (!strcmp(tagName, "transpose")) {
				modulatorTranspose[1] += reader.readTagOrAttributeValueInt();
				reader.exitTag("transpose");
			}
			else if (!strcmp(tagName, "cents")) {
				modulatorCents[1] = reader.readTagOrAttributeValueInt();
				reader.exitTag("cents");
			}
			else if (!strcmp(tagName, "retrigPhase")) {
				modulatorRetriggerPhase[1] = reader.readTagOrAttributeValueInt();
				reader.exitTag("retrigPhase");
			}
			else if (!strcmp(tagName, "warp")) {
				analogWarpTypes[1] = stringToWarpType(reader.readTagOrAttributeValue());
				reader.exitTag("warp");
			}
			else if (!strcmp(tagName, "ratio")) {
				analogWarpRatios[1] = reader.readTagOrAttributeValueInt();
				reader.exitTag("ratio");
			}
			else if (!strcmp(tagName, "detune")) {
				analogWarpDetunes[1] = std::clamp(reader.readTagOrAttributeValueInt(), -kMaxWarpDetune, kMaxWarpDetune);
				reader.exitTag("detune");
			}
			else if (!strcmp(tagName, "toModulator1")) {
				modulator1ToModulator0 = reader.readTagOrAttributeValueInt();
				if (modulator1ToModulator0 != 0) {
					modulator1ToModulator0 = 1;
				}
				reader.exitTag("toModulator1");
			}
			else if (!strcmp(tagName, "routing")) {
				physicalRouting = stringToPhysicalRouting(reader.readTagOrAttributeValue());
				reader.exitTag("routing");
			}
			else {
				reader.exitTag(tagName);
			}
		}
		reader.exitTag("modulator2", true);
	}

	else if (!strcmp(tagName, "transpose")) {
		transpose = reader.readTagOrAttributeValueInt();
		reader.exitTag("transpose");
	}
	else if (!strcmp(tagName, "cents")) {
		cents = reader.readTagOrAttributeValueInt();
		reader.exitTag("cents");
	}

	else if (!strcmp(tagName, "noiseVolume")) {
		ENSURE_PARAM_MANAGER_EXISTS
		patchedParams->readParam(reader, patchedParamsSummary, params::LOCAL_NOISE_VOLUME, readAutomationUpToPos);
		reader.exitTag("noiseVolume");
	}
	else if (!strncmp(tagName, "keos", 4)) { // SynthMode::KEOS's params, dispatched from the shared tag/param table
		ENSURE_PARAM_MANAGER_EXISTS
		if (!readKeosParamTagFromFile(reader, tagName, patchedParams, patchedParamsSummary, readAutomationUpToPos)) {
			return Error::RESULT_TAG_UNUSED;
		}
	}

	else if (!strcmp(tagName,
	                 "portamento")) { // This is here for compatibility only for people (Lou and Ian) who saved songs
		                              // with firmware in September 2016
		ENSURE_PARAM_MANAGER_EXISTS
		unpatchedParams->readParam(reader, unpatchedParamsSummary, params::UNPATCHED_PORTAMENTO, readAutomationUpToPos);
		reader.exitTag("portamento");
	}

	// For backwards compatibility. If off, switch off for all operators
	else if (!strcmp(tagName, "oscillatorReset")) {
		int32_t value = reader.readTagOrAttributeValueInt();
		if (!value) {
			for (int32_t s = 0; s < kNumSources; s++) {
				oscRetriggerPhase[s] = 0xFFFFFFFF;
			}
			for (int32_t m = 0; m < kNumModulators; m++) {
				modulatorRetriggerPhase[m] = 0xFFFFFFFF;
			}
		}
		reader.exitTag("oscillatorReset");
	}

	else if (!strcmp(tagName, "unison")) {
		reader.match('{');
		while (*(tagName = reader.readNextTagOrAttributeName())) {
			if (!strcmp(tagName, "num")) {
				int32_t contents = reader.readTagOrAttributeValueInt();
				// At least 1: render indexes unison part numUnison - 1 and divides by sqrt(numUnison). Modes
				// whose engine owns unison pin to 1 here; setSynthMode() re-pins when it reads the mode tag,
				// whichever order the two tags arrive in
				numUnison =
				    synth_mode::allowsUnison(synthMode) ? std::clamp(contents, 1_i32, (int32_t)kMaxNumVoicesUnison) : 1;
				reader.exitTag("num");
			}
			else if (!strcmp(tagName, "detune")) {
				int32_t contents = reader.readTagOrAttributeValueInt();
				unisonDetune = std::clamp(contents, 0_i32, kMaxUnisonDetune);
				reader.exitTag("detune");
			}
			else if (!strcmp(tagName, "spread")) {
				int32_t contents = reader.readTagOrAttributeValueInt();
				unisonStereoSpread = std::clamp(contents, 0_i32, kMaxUnisonStereoSpread);
				reader.exitTag("spread");
			}
			else {
				reader.exitTag(tagName);
			}
		}
		reader.exitTag("unison", true);
	}

	else if (!strcmp(tagName, "oscAPitchAdjust")) {
		ENSURE_PARAM_MANAGER_EXISTS
		patchedParams->readParam(reader, patchedParamsSummary, params::LOCAL_OSC_A_PITCH_ADJUST, readAutomationUpToPos);
		reader.exitTag("oscAPitchAdjust");
	}

	else if (!strcmp(tagName, "oscBPitchAdjust")) {
		ENSURE_PARAM_MANAGER_EXISTS
		patchedParams->readParam(reader, patchedParamsSummary, params::LOCAL_OSC_B_PITCH_ADJUST, readAutomationUpToPos);
		reader.exitTag("oscBPitchAdjust");
	}

	else if (!strcmp(tagName, "mod1PitchAdjust")) {
		ENSURE_PARAM_MANAGER_EXISTS
		patchedParams->readParam(reader, patchedParamsSummary, params::LOCAL_MODULATOR_0_PITCH_ADJUST,
		                         readAutomationUpToPos);
		reader.exitTag("mod1PitchAdjust");
	}

	else if (!strcmp(tagName, "mod2PitchAdjust")) {
		ENSURE_PARAM_MANAGER_EXISTS
		patchedParams->readParam(reader, patchedParamsSummary, params::LOCAL_MODULATOR_1_PITCH_ADJUST,
		                         readAutomationUpToPos);
		reader.exitTag("mod2PitchAdjust");
	}

	// Stuff from the early-2016 format, for compatibility
	else if (!strcmp(tagName, "fileName")) {
		ENSURE_PARAM_MANAGER_EXISTS

		MultisampleRange* range = (MultisampleRange*)sources[0].getOrCreateFirstRange();
		if (!range) {
			return Error::INSUFFICIENT_RAM;
		}

		range->getAudioFileHolder()->filePath.set(reader.readTagOrAttributeValue());
		sources[0].oscType = OscType::SAMPLE;
		paramManager->getPatchedParamSet()->params[params::LOCAL_ENV_0_ATTACK].setCurrentValueBasicForSetup(
		    getParamFromUserValue(params::LOCAL_ENV_0_ATTACK, 0));
		paramManager->getPatchedParamSet()->params[params::LOCAL_ENV_0_DECAY].setCurrentValueBasicForSetup(
		    getParamFromUserValue(params::LOCAL_ENV_0_DECAY, 20));
		paramManager->getPatchedParamSet()->params[params::LOCAL_ENV_0_SUSTAIN].setCurrentValueBasicForSetup(
		    getParamFromUserValue(params::LOCAL_ENV_0_SUSTAIN, 50));
		paramManager->getPatchedParamSet()->params[params::LOCAL_ENV_0_RELEASE].setCurrentValueBasicForSetup(
		    getParamFromUserValue(params::LOCAL_ENV_0_RELEASE, 0));
		paramManager->getPatchedParamSet()->params[params::LOCAL_OSC_A_VOLUME].setCurrentValueBasicForSetup(
		    getParamFromUserValue(params::LOCAL_OSC_B_VOLUME, 50));
		paramManager->getPatchedParamSet()->params[params::LOCAL_OSC_B_VOLUME].setCurrentValueBasicForSetup(
		    getParamFromUserValue(params::LOCAL_OSC_B_VOLUME, 0));

		reader.exitTag("fileName");
	}

	else if (!strcmp(tagName, "cents")) {
		int8_t newCents = reader.readTagOrAttributeValueInt();
		// We don't need to call the setTranspose method here, because this will get called soon anyway, once the sample
		// rate is known
		sources[0].cents = (std::max((int8_t)-50, std::min((int8_t)50, newCents)));
		reader.exitTag("cents");
	}
	else if (!strcmp(tagName, "continuous")) {
		sources[0].repeatMode = static_cast<SampleRepeatMode>(reader.readTagOrAttributeValueInt());
		sources[0].repeatMode = std::min(sources[0].repeatMode, static_cast<SampleRepeatMode>(kNumRepeatModes - 1));
		reader.exitTag("continuous");
	}
	else if (!strcmp(tagName, "reversed")) {
		sources[0].sampleControls.reversed = reader.readTagOrAttributeValueInt();
		reader.exitTag("reversed");
	}
	else if (!strcmp(tagName, "zone")) {
		reader.match('{');
		MultisampleRange* range = (MultisampleRange*)sources[0].getOrCreateFirstRange();
		if (!range) {
			return Error::INSUFFICIENT_RAM;
		}

		range->sampleHolder.startMSec = 0;
		range->sampleHolder.endMSec = 0;
		range->sampleHolder.startPos = 0;
		range->sampleHolder.endPos = 0;
		while (*(tagName = reader.readNextTagOrAttributeName())) {
			// Because this is for old, early-2016 format, there'll only be seconds and milliseconds in here, not
			// samples
			if (!strcmp(tagName, "startSeconds")) {
				range->sampleHolder.startMSec += reader.readTagOrAttributeValueInt() * 1000;
				reader.exitTag("startSeconds");
			}
			else if (!strcmp(tagName, "startMilliseconds")) {
				range->sampleHolder.startMSec += reader.readTagOrAttributeValueInt();
				reader.exitTag("startMilliseconds");
			}
			else if (!strcmp(tagName, "endSeconds")) {
				range->sampleHolder.endMSec += reader.readTagOrAttributeValueInt() * 1000;
				reader.exitTag("endSeconds");
			}
			else if (!strcmp(tagName, "endMilliseconds")) {
				range->sampleHolder.endMSec += reader.readTagOrAttributeValueInt();
				reader.exitTag("endMilliseconds");
			}
			else {
				reader.exitTag(tagName);
			}
		}
		reader.exitTag("zone", true);
	}

	else if (!strcmp(tagName, "ringMod")) {
		int32_t contents = reader.readTagOrAttributeValueInt();
		if (contents == 1) {
			writeSynthMode(SynthMode::RINGMOD);
		}
		reader.exitTag("ringMod");
	}

	else if (!strcmp(tagName, "modKnobs")) {

		int32_t k = 0;
		int32_t w = 0;
		reader.match('[');
		while (reader.match('{') && *(tagName = reader.readNextTagOrAttributeName())) {
			if (!strcmp(tagName, "modKnob")) {
				reader.match('{');
				uint8_t p = params::GLOBAL_NONE;
				PatchSource s = PatchSource::NOT_AVAILABLE;
				PatchSource s2 = PatchSource::NOT_AVAILABLE;

				while (*(tagName = reader.readNextTagOrAttributeName())) {
					if (!strcmp(tagName, "controlsParam")) {
						p = params::fileStringToParam(params::Kind::UNPATCHED_SOUND, reader.readTagOrAttributeValue(),
						                              true);
					}
					else if (!strcmp(tagName, "patchAmountFromSource")) {
						s = stringToSource(reader.readTagOrAttributeValue());
					}
					else if (!strcmp(tagName, "patchAmountFromSecondSource")) {
						s2 = stringToSource(reader.readTagOrAttributeValue());
					}
					reader.exitTag(tagName);
				}
				reader.match('}'); // exit modKnobs value field.

				if (k < kNumModButtons) { // Ensure we're not loading more than actually fit in our array
					if (p != params::GLOBAL_NONE
					    && p != params::PLACEHOLDER_RANGE) { // Discard any unlikely "range" ones from before V3.2.0,
						                                     // for complex reasons
						ModKnob& new_knob = modKnobs[k][w];

						if (s == PatchSource::NOT_AVAILABLE) {
							new_knob.paramDescriptor.setToHaveParamOnly(p);
						}
						else if (s2 == PatchSource::NOT_AVAILABLE) {
							new_knob.paramDescriptor.setToHaveParamAndSource(p, s);
						}
						else {
							new_knob.paramDescriptor.setToHaveParamAndTwoSources(p, s, s2);
						}

						ensureKnobReferencesCorrectVolume(new_knob);
					}
				}

				w++;
				if (w == kNumPhysicalModKnobs) {
					w = 0;
					k++;
				}
			}
			reader.exitTag(NULL, true); // Exit modKnob proper
		}
		reader.exitTag("modKnobs");
		reader.match(']');
	}

	else if (!strcmp(tagName, "patchCables")) {
		ENSURE_PARAM_MANAGER_EXISTS
		paramManager->getPatchCableSet()->readPatchCablesFromFile(reader, readAutomationUpToPos);
		reader.exitTag("patchCables");
	}

	else if (!strcmp(tagName, "volume")) {
		ENSURE_PARAM_MANAGER_EXISTS
		patchedParams->readParam(reader, patchedParamsSummary, params::GLOBAL_VOLUME_POST_FX, readAutomationUpToPos);
		reader.exitTag("volume");
	}

	else if (!strcmp(tagName, "pan")) {
		ENSURE_PARAM_MANAGER_EXISTS
		patchedParams->readParam(reader, patchedParamsSummary, params::LOCAL_PAN, readAutomationUpToPos);
		reader.exitTag("pan");
	}

	else if (!strcmp(tagName, "pitchAdjust")) {
		ENSURE_PARAM_MANAGER_EXISTS
		patchedParams->readParam(reader, patchedParamsSummary, params::LOCAL_PITCH_ADJUST, readAutomationUpToPos);
		reader.exitTag("pitchAdjust");
	}

	else if (!strcmp(tagName, "modFXType")) {
		bool result = setModFXType(readModFXType(reader)); // This might not work if not enough RAM
		if (!result) {
			display->displayError(Error::INSUFFICIENT_RAM);
		}
		reader.exitTag("modFXType");
	}

	else if (!strcmp(tagName, "fx")) {
		while (*(tagName = reader.readNextTagOrAttributeName())) {

			if (!strcmp(tagName, "type")) {
				bool result = setModFXType(readModFXType(reader)); // This might not work if not enough RAM
				if (!result) {
					display->displayError(Error::INSUFFICIENT_RAM);
				}
				reader.exitTag("type");
			}
			else if (!strcmp(tagName, "rate")) {
				ENSURE_PARAM_MANAGER_EXISTS
				patchedParams->readParam(reader, patchedParamsSummary, params::GLOBAL_MOD_FX_RATE,
				                         readAutomationUpToPos);
				reader.exitTag("rate");
			}
			else if (!strcmp(tagName, "feedback")) {
				// This is for compatibility with old files. Some reverse calculation needs to be done.
				int32_t finalValue = reader.readTagOrAttributeValueInt();
				int32_t i =
				    (1 - pow(1 - ((float)finalValue / 2147483648), (float)1 / 3)) / 0.74 * 4294967296 - 2147483648;
				ENSURE_PARAM_MANAGER_EXISTS
				paramManager->getUnpatchedParamSet()
				    ->params[params::UNPATCHED_MOD_FX_FEEDBACK]
				    .setCurrentValueBasicForSetup(i);
				reader.exitTag("feedback");
			}
			else if (!strcmp(tagName, "offset")) {
				// This is for compatibility with old files. Some reverse calculation needs to be done.
				int32_t contents = reader.readTagOrAttributeValueInt();
				int32_t value = ((int64_t)contents << 8) - 2147483648;
				ENSURE_PARAM_MANAGER_EXISTS
				paramManager->getUnpatchedParamSet()
				    ->params[params::UNPATCHED_MOD_FX_OFFSET]
				    .setCurrentValueBasicForSetup(value);
				reader.exitTag("offset");
			}
			else if (!strcmp(tagName, "depth")) {
				ENSURE_PARAM_MANAGER_EXISTS
				patchedParams->readParam(reader, patchedParamsSummary, params::GLOBAL_MOD_FX_DEPTH,
				                         readAutomationUpToPos);
				reader.exitTag("depth");
			}
			else {
				reader.exitTag(tagName);
			}
		}
		reader.exitTag("fx");
	}

	else if (int32_t e = envelopeSettingsTagIndex(tagName); e >= 0) {
		reader.match('{');
		while (*(tagName = reader.readNextTagOrAttributeName())) {
			if (!strcmp(tagName, "mode")) {
				envelopeConfig[e].mode = deluge::modulation::stringToEnvelopeMode(reader.readTagOrAttributeValue());
				reader.exitTag("mode");
			}
			else if (!strcmp(tagName, "curve")) {
				envelopeConfig[e].setCurve(reader.readTagOrAttributeValueInt());
				reader.exitTag("curve");
			}
			else if (!strcmp(tagName, "follow")) {
				envelopeConfig[e].follow = deluge::modulation::stringToEnvelopeFollow(reader.readTagOrAttributeValue());
				reader.exitTag("follow");
			}
			else {
				reader.exitTag(tagName);
			}
		}
		reader.exitTag(kEnvelopeSettingsTags[e], true);
	}

	else if (!strcmp(tagName, "lfo1")) {
		// Set default values in case they are not configured.
		lfoConfig[LFO1_ID].syncLevel = SYNC_LEVEL_NONE;
		lfoConfig[LFO1_ID].syncType = SYNC_TYPE_EVEN;
		int32_t warbleVersion = 0;
		reader.match('{');
		while (*(tagName = reader.readNextTagOrAttributeName())) {
			if (!strcmp(tagName, "type")) {
				lfoConfig[LFO1_ID].waveType = stringToLFOType(reader.readTagOrAttributeValue());
				reader.exitTag("type");
			}
			else if (!strcmp(tagName, "rate")) {
				ENSURE_PARAM_MANAGER_EXISTS
				patchedParams->readParam(reader, patchedParamsSummary, params::GLOBAL_LFO_FREQ_1,
				                         readAutomationUpToPos);
				reader.exitTag("rate");
			}
			else if (!strcmp(tagName, "syncType")) {
				lfoConfig[LFO1_ID].syncType = (SyncType)reader.readTagOrAttributeValueInt();
				reader.exitTag("syncType");
			}
			else if (!strcmp(tagName, "syncLevel")) {
				lfoConfig[LFO1_ID].syncLevel =
				    (SyncLevel)song->convertSyncLevelFromFileValueToInternalValue(reader.readTagOrAttributeValueInt());
				reader.exitTag("syncLevel");
			}
			else if (!strcmp(tagName, "warbleVersion")) {
				warbleVersion = reader.readTagOrAttributeValueInt();
				reader.exitTag("warbleVersion");
			}
			else {
				reader.exitTag(tagName);
			}
		}
		reader.exitTag("lfo1", true);
		markLegacyWarble(LFO1_ID, warbleVersion);
		resyncGlobalLFOs();
	}

	else if (!strcmp(tagName, "lfo2")) {
		// Set default values in case they are not configured.
		lfoConfig[LFO2_ID].syncLevel = SYNC_LEVEL_NONE;
		lfoConfig[LFO2_ID].syncType = SYNC_TYPE_EVEN;
		int32_t warbleVersion = 0;
		reader.match('{');
		while (*(tagName = reader.readNextTagOrAttributeName())) {
			if (!strcmp(tagName, "type")) {
				lfoConfig[LFO2_ID].waveType = stringToLFOType(reader.readTagOrAttributeValue());
				reader.exitTag("type");
			}
			else if (!strcmp(tagName, "rate")) {
				ENSURE_PARAM_MANAGER_EXISTS
				patchedParams->readParam(reader, patchedParamsSummary, params::LOCAL_LFO_LOCAL_FREQ_1,
				                         readAutomationUpToPos);
				reader.exitTag("rate");
			}
			else if (!strcmp(tagName, "syncType")) {
				lfoConfig[LFO2_ID].syncType = (SyncType)reader.readTagOrAttributeValueInt();
				reader.exitTag("syncType");
			}
			else if (!strcmp(tagName, "syncLevel")) {
				lfoConfig[LFO2_ID].syncLevel =
				    (SyncLevel)song->convertSyncLevelFromFileValueToInternalValue(reader.readTagOrAttributeValueInt());
				reader.exitTag("syncLevel");
			}
			else if (!strcmp(tagName, "warbleVersion")) {
				warbleVersion = reader.readTagOrAttributeValueInt();
				reader.exitTag("warbleVersion");
			}
			else {
				reader.exitTag(tagName);
			}
		}
		reader.exitTag("lfo2", true);
		markLegacyWarble(LFO2_ID, warbleVersion);
		// No resync for LFO2
	}

	else if (!strcmp(tagName, "lfo3")) {
		// Set default values in case they are not configured.
		lfoConfig[LFO3_ID].syncLevel = SYNC_LEVEL_NONE;
		lfoConfig[LFO3_ID].syncType = SYNC_TYPE_EVEN;
		int32_t warbleVersion = 0;
		reader.match('{');
		while (*(tagName = reader.readNextTagOrAttributeName())) {
			if (!strcmp(tagName, "type")) {
				lfoConfig[LFO3_ID].waveType = stringToLFOType(reader.readTagOrAttributeValue());
				reader.exitTag("type");
			}
			else if (!strcmp(tagName, "rate")) {
				ENSURE_PARAM_MANAGER_EXISTS
				patchedParams->readParam(reader, patchedParamsSummary, params::GLOBAL_LFO_FREQ_2,
				                         readAutomationUpToPos);
				reader.exitTag("rate");
			}
			else if (!strcmp(tagName, "syncType")) {
				lfoConfig[LFO3_ID].syncType = (SyncType)reader.readTagOrAttributeValueInt();
				reader.exitTag("syncType");
			}
			else if (!strcmp(tagName, "syncLevel")) {
				lfoConfig[LFO3_ID].syncLevel =
				    (SyncLevel)song->convertSyncLevelFromFileValueToInternalValue(reader.readTagOrAttributeValueInt());
				reader.exitTag("syncLevel");
			}
			else if (!strcmp(tagName, "warbleVersion")) {
				warbleVersion = reader.readTagOrAttributeValueInt();
				reader.exitTag("warbleVersion");
			}
			else {
				reader.exitTag(tagName);
			}
		}
		reader.exitTag("lfo3", true);
		markLegacyWarble(LFO3_ID, warbleVersion);
		resyncGlobalLFOs();
	}

	else if (!strcmp(tagName, "lfo4")) {
		// Set default values in case they are not configured.
		lfoConfig[LFO4_ID].syncLevel = SYNC_LEVEL_NONE;
		lfoConfig[LFO4_ID].syncType = SYNC_TYPE_EVEN;
		int32_t warbleVersion = 0;
		reader.match('{');
		while (*(tagName = reader.readNextTagOrAttributeName())) {
			if (!strcmp(tagName, "type")) {
				lfoConfig[LFO4_ID].waveType = stringToLFOType(reader.readTagOrAttributeValue());
				reader.exitTag("type");
			}
			else if (!strcmp(tagName, "rate")) {
				ENSURE_PARAM_MANAGER_EXISTS
				patchedParams->readParam(reader, patchedParamsSummary, params::LOCAL_LFO_LOCAL_FREQ_2,
				                         readAutomationUpToPos);
				reader.exitTag("rate");
			}
			else if (!strcmp(tagName, "syncType")) {
				lfoConfig[LFO4_ID].syncType = (SyncType)reader.readTagOrAttributeValueInt();
				reader.exitTag("syncType");
			}
			else if (!strcmp(tagName, "syncLevel")) {
				lfoConfig[LFO4_ID].syncLevel =
				    (SyncLevel)song->convertSyncLevelFromFileValueToInternalValue(reader.readTagOrAttributeValueInt());
				reader.exitTag("syncLevel");
			}
			else if (!strcmp(tagName, "warbleVersion")) {
				warbleVersion = reader.readTagOrAttributeValueInt();
				reader.exitTag("warbleVersion");
			}
			else {
				reader.exitTag(tagName);
			}
		}
		reader.exitTag("lfo4", true);
		markLegacyWarble(LFO4_ID, warbleVersion);
		// No resync for LFO4
	}

	else if (!strcmp(tagName, "sideChainSend")) {
		sideChainSendLevel = reader.readTagOrAttributeValueInt();
		reader.exitTag("sideChainSend");
	}

	else if (!strcmp(tagName, "lpf")) {
		bool switchedOn = true; // For backwards compatibility with pre November 2015 files
		reader.match('{');
		while (*(tagName = reader.readNextTagOrAttributeName())) {
			if (!strcmp(tagName, "status")) {
				int32_t contents = reader.readTagOrAttributeValueInt();
				switchedOn = std::max((int32_t)0, std::min((int32_t)1, contents));
				reader.exitTag("status");
			}
			else if (!strcmp(tagName, "frequency")) {
				ENSURE_PARAM_MANAGER_EXISTS
				patchedParams->readParam(reader, patchedParamsSummary, params::LOCAL_LPF_FREQ, readAutomationUpToPos);
				reader.exitTag("frequency");
			}
			else if (!strcmp(tagName, "morph")) {
				ENSURE_PARAM_MANAGER_EXISTS
				patchedParams->readParam(reader, patchedParamsSummary, params::LOCAL_LPF_MORPH, readAutomationUpToPos);
				reader.exitTag("morph");
			}
			else if (!strcmp(tagName, "resonance")) {
				ENSURE_PARAM_MANAGER_EXISTS
				patchedParams->readParam(reader, patchedParamsSummary, params::LOCAL_LPF_RESONANCE,
				                         readAutomationUpToPos);
				reader.exitTag("resonance");
			}
			else if (!strcmp(tagName, "mode")) { // For old, pre- October 2016 files
				lpfMode = stringToLPFType(reader.readTagOrAttributeValue());
				reader.exitTag("mode");
			}
			else {
				reader.exitTag(tagName);
			}
		}
		if (!switchedOn) {
			ENSURE_PARAM_MANAGER_EXISTS
			paramManager->getPatchedParamSet()->params[params::LOCAL_LPF_FREQ].setCurrentValueBasicForSetup(
			    getParamFromUserValue(params::LOCAL_LPF_FREQ, 50));
		}

		reader.exitTag("lpf", true);
	}

	else if (!strcmp(tagName, "hpf")) {
		bool switchedOn = true; // For backwards compatibility with pre November 2015 files
		reader.match('{');
		while (*(tagName = reader.readNextTagOrAttributeName())) {
			if (!strcmp(tagName, "status")) {
				int32_t contents = reader.readTagOrAttributeValueInt();
				switchedOn = std::max((int32_t)0, std::min((int32_t)1, contents));
				reader.exitTag("status");
			}
			else if (!strcmp(tagName, "frequency")) {
				ENSURE_PARAM_MANAGER_EXISTS
				patchedParams->readParam(reader, patchedParamsSummary, params::LOCAL_HPF_FREQ, readAutomationUpToPos);
				reader.exitTag("frequency");
			}
			else if (!strcmp(tagName, "resonance")) {
				ENSURE_PARAM_MANAGER_EXISTS
				patchedParams->readParam(reader, patchedParamsSummary, params::LOCAL_HPF_RESONANCE,
				                         readAutomationUpToPos);
				reader.exitTag("resonance");
			}
			else if (!strcmp(tagName, "morph")) {
				ENSURE_PARAM_MANAGER_EXISTS
				patchedParams->readParam(reader, patchedParamsSummary, params::LOCAL_HPF_MORPH, readAutomationUpToPos);
				reader.exitTag("morph");
			}
			else {
				reader.exitTag(tagName);
			}
		}
		if (!switchedOn) {
			ENSURE_PARAM_MANAGER_EXISTS
			paramManager->getPatchedParamSet()->params[params::LOCAL_HPF_FREQ].setCurrentValueBasicForSetup(
			    getParamFromUserValue(params::LOCAL_HPF_FREQ, 50));
		}

		reader.exitTag("hpf", true);
	}

	else if (!strcmp(tagName, "envelope1")) {
		reader.match('{');
		while (*(tagName = reader.readNextTagOrAttributeName())) {
			if (!strcmp(tagName, "attack")) {
				ENSURE_PARAM_MANAGER_EXISTS
				patchedParams->readParam(reader, patchedParamsSummary, params::LOCAL_ENV_0_ATTACK,
				                         readAutomationUpToPos);
				reader.exitTag("attack");
			}
			else if (!strcmp(tagName, "decay")) {
				ENSURE_PARAM_MANAGER_EXISTS
				patchedParams->readParam(reader, patchedParamsSummary, params::LOCAL_ENV_0_DECAY,
				                         readAutomationUpToPos);
				reader.exitTag("decay");
			}
			else if (!strcmp(tagName, "sustain")) {
				ENSURE_PARAM_MANAGER_EXISTS
				patchedParams->readParam(reader, patchedParamsSummary, params::LOCAL_ENV_0_SUSTAIN,
				                         readAutomationUpToPos);
				reader.exitTag("sustain");
			}
			else if (!strcmp(tagName, "release")) {
				ENSURE_PARAM_MANAGER_EXISTS
				patchedParams->readParam(reader, patchedParamsSummary, params::LOCAL_ENV_0_RELEASE,
				                         readAutomationUpToPos);
				reader.exitTag("release");
			}
			else {
				reader.exitTag(tagName);
			}
		}

		reader.exitTag("envelope1", true);
	}

	else if (!strcmp(tagName, "envelope2")) {
		reader.match('{');
		while (*(tagName = reader.readNextTagOrAttributeName())) {
			if (!strcmp(tagName, "attack")) {
				ENSURE_PARAM_MANAGER_EXISTS
				patchedParams->readParam(reader, patchedParamsSummary, params::LOCAL_ENV_1_ATTACK,
				                         readAutomationUpToPos);
				reader.exitTag("attack");
			}
			else if (!strcmp(tagName, "decay")) {
				ENSURE_PARAM_MANAGER_EXISTS
				patchedParams->readParam(reader, patchedParamsSummary, params::LOCAL_ENV_1_DECAY,
				                         readAutomationUpToPos);
				reader.exitTag("decay");
			}
			else if (!strcmp(tagName, "sustain")) {
				ENSURE_PARAM_MANAGER_EXISTS
				patchedParams->readParam(reader, patchedParamsSummary, params::LOCAL_ENV_1_SUSTAIN,
				                         readAutomationUpToPos);
				reader.exitTag("sustain");
			}
			else if (!strcmp(tagName, "release")) {
				ENSURE_PARAM_MANAGER_EXISTS
				patchedParams->readParam(reader, patchedParamsSummary, params::LOCAL_ENV_1_RELEASE,
				                         readAutomationUpToPos);
				reader.exitTag("release");
			}
			else {
				reader.exitTag(tagName);
			}
		}

		reader.exitTag("envelope2", true);
	}

	else if (!strcmp(tagName, "envelope3")) {
		reader.match('{');
		while (*(tagName = reader.readNextTagOrAttributeName())) {
			if (!strcmp(tagName, "attack")) {
				ENSURE_PARAM_MANAGER_EXISTS
				patchedParams->readParam(reader, patchedParamsSummary, params::LOCAL_ENV_2_ATTACK,
				                         readAutomationUpToPos);
				reader.exitTag("attack");
			}
			else if (!strcmp(tagName, "decay")) {
				ENSURE_PARAM_MANAGER_EXISTS
				patchedParams->readParam(reader, patchedParamsSummary, params::LOCAL_ENV_2_DECAY,
				                         readAutomationUpToPos);
				reader.exitTag("decay");
			}
			else if (!strcmp(tagName, "sustain")) {
				ENSURE_PARAM_MANAGER_EXISTS
				patchedParams->readParam(reader, patchedParamsSummary, params::LOCAL_ENV_2_SUSTAIN,
				                         readAutomationUpToPos);
				reader.exitTag("sustain");
			}
			else if (!strcmp(tagName, "release")) {
				ENSURE_PARAM_MANAGER_EXISTS
				patchedParams->readParam(reader, patchedParamsSummary, params::LOCAL_ENV_2_RELEASE,
				                         readAutomationUpToPos);
				reader.exitTag("release");
			}
			else {
				reader.exitTag(tagName);
			}
		}

		reader.exitTag("envelope3", true);
	}

	else if (!strcmp(tagName, "envelope4")) {
		reader.match('{');
		while (*(tagName = reader.readNextTagOrAttributeName())) {
			if (!strcmp(tagName, "attack")) {
				ENSURE_PARAM_MANAGER_EXISTS
				patchedParams->readParam(reader, patchedParamsSummary, params::LOCAL_ENV_3_ATTACK,
				                         readAutomationUpToPos);
				reader.exitTag("attack");
			}
			else if (!strcmp(tagName, "decay")) {
				ENSURE_PARAM_MANAGER_EXISTS
				patchedParams->readParam(reader, patchedParamsSummary, params::LOCAL_ENV_3_DECAY,
				                         readAutomationUpToPos);
				reader.exitTag("decay");
			}
			else if (!strcmp(tagName, "sustain")) {
				ENSURE_PARAM_MANAGER_EXISTS
				patchedParams->readParam(reader, patchedParamsSummary, params::LOCAL_ENV_3_SUSTAIN,
				                         readAutomationUpToPos);
				reader.exitTag("sustain");
			}
			else if (!strcmp(tagName, "release")) {
				ENSURE_PARAM_MANAGER_EXISTS
				patchedParams->readParam(reader, patchedParamsSummary, params::LOCAL_ENV_3_RELEASE,
				                         readAutomationUpToPos);
				reader.exitTag("release");
			}
			else {
				reader.exitTag(tagName);
			}
		}

		reader.exitTag("envelope3", true);
	}

	else if (!strcmp(tagName, "polyphonic")) {
		polyphonic = stringToPolyphonyMode(reader.readTagOrAttributeValue());
		reader.exitTag("polyphonic");
	}

	else if (!strcmp(tagName, "maxVoices")) {
		maxVoiceCount = reader.readTagOrAttributeValueInt();
		reader.exitTag("maxVoices");
	}

	else if (!strcmp(tagName, "voicePriority")) {
		voicePriority = static_cast<VoicePriority>(reader.readTagOrAttributeValueInt());
		reader.exitTag("voicePriority");
	}

	else if (!strcmp(tagName, "reverbAmount")) {
		ENSURE_PARAM_MANAGER_EXISTS
		patchedParams->readParam(reader, patchedParamsSummary, params::GLOBAL_REVERB_AMOUNT, readAutomationUpToPos);
		reader.exitTag("reverbAmount");
	}

	else if (!strcmp(tagName, "defaultParams")) {
		ENSURE_PARAM_MANAGER_EXISTS
		Sound::readParamsFromFile(reader, paramManager, readAutomationUpToPos);
		reader.exitTag("defaultParams");
	}
	else if (!strcmp(tagName, "waveFold")) {
		ENSURE_PARAM_MANAGER_EXISTS
		patchedParams->readParam(reader, patchedParamsSummary, params::LOCAL_FOLD, readAutomationUpToPos);
		reader.exitTag("waveFold");
	}
	else if (!strcmp(tagName, "midiOutput")) {
		reader.match('{');
		while (*(tagName = reader.readNextTagOrAttributeName())) {
			if (!strcmp(tagName, "channel")) {
				outputMidiChannel = reader.readTagOrAttributeValueInt();
				reader.exitTag("channel");
			}
			else if (!strcmp(tagName, "noteForDrum")) {
				outputMidiNoteForDrum = reader.readTagOrAttributeValueInt();
				reader.exitTag("noteForDrum");
			}
			else {
				reader.exitTag(tagName);
			}
		}
		reader.exitTag("midiOutput", true);
	}

	else {
		Error result = ModControllableAudio::readTagFromFile(reader, tagName, paramManager, readAutomationUpToPos,
		                                                     arpSettings, song);
		if (result == Error::NONE) {}
		else if (result != Error::RESULT_TAG_UNUSED) {
			return result;
		}
		else if (readTagFromFile(reader, tagName)) {}
		else {
			result = activeDeserializer->tryReadingFirmwareTagFromFile(tagName, false);
			if (result != Error::NONE && result != Error::RESULT_TAG_UNUSED) {
				return result;
			}
			reader.exitTag();
		}
	}

	return Error::NONE;
}

// Exists for the purpose of potentially correcting an incorrect file as it's loaded
void Sound::ensureKnobReferencesCorrectVolume(Knob& knob) {
	int32_t p = knob.paramDescriptor.getJustTheParam();

	if (p == params::GLOBAL_VOLUME_POST_REVERB_SEND || p == params::GLOBAL_VOLUME_POST_FX
	    || p == params::LOCAL_VOLUME) {
		if (knob.paramDescriptor.isJustAParam()) {
			knob.paramDescriptor.setToHaveParamOnly(params::GLOBAL_VOLUME_POST_FX);
		}
		else if (knob.paramDescriptor.getTopLevelSource() == PatchSource::SIDECHAIN) {
			knob.paramDescriptor.changeParam(params::GLOBAL_VOLUME_POST_REVERB_SEND);
		}
		else {
			knob.paramDescriptor.changeParam(params::LOCAL_VOLUME);
		}
	}
}

void Sound::setAnalogWarpType(int32_t modulator, AnalogWarpType type, Song* song) {
	analogWarpTypes[modulator] = type;
	setupPatchingForAllParamManagers(song);
}

PatchCableAcceptance Sound::modulatorCableAcceptance(int32_t modulator, WarperControl control,
                                                     ParamManager* paramManager) {
	// Only to what the modulator does: in the virtual analog and physical modes what its warp reads, as its menus show
	if (!modulatorControlApplies(synthMode, analogWarpTypes[modulator], control)) {
		return PatchCableAcceptance::DISALLOWED;
	}
	if (synth_mode::usesPhysicalModels(synthMode)) {
		// A resonator's level, ratio and stiffness or structure act at any value: a cable to one never waits for the
		// level or the feedback
		return PatchCableAcceptance::ALLOWED;
	}
	// A modulator at the bottom of its level does nothing (an FM mode modulator, and a complex warper that reads its
	// level), and one at the bottom of its feedback has no feedback to move, so a cable waits for them. Sync doesn't
	// read its level: a cable to its ratio acts at any level
	const bool levelMatters =
	    !synth_mode::usesAnalogOscillators(synthMode) || warpUses(analogWarpTypes[modulator], WarperControl::LEVEL);
	const bool levelUp =
	    !levelMatters || paramEverAboveMinimum(params::LOCAL_MODULATOR_0_VOLUME + modulator, paramManager);
	// (Phase distortion's is how sharp its bends are, which are there at the bottom of it too)
	const bool distorts =
	    synth_mode::usesAnalogOscillators(synthMode) && analogWarpTypes[modulator] == AnalogWarpType::PHASE_DISTORTION;
	const bool feedbackUp = control != WarperControl::FEEDBACK || distorts
	                        || paramEverAboveMinimum(params::LOCAL_MODULATOR_0_FEEDBACK + modulator, paramManager);
	return (levelUp && feedbackUp) ? PatchCableAcceptance::ALLOWED : PatchCableAcceptance::EDITABLE;
}

// p=255 means we're just querying the source to see if it can be patched to anything
PatchCableAcceptance Sound::maySourcePatchToParam(PatchSource s, uint8_t p, ParamManager* paramManager) {

	if (s == PatchSource::NOTE && isDrum()) {
		return PatchCableAcceptance::DISALLOWED;
	}

	if (p != 255 && s != PatchSource::NOT_AVAILABLE && s >= kFirstLocalSource && p >= params::FIRST_GLOBAL) {
		return PatchCableAcceptance::DISALLOWED; // Can't patch local source to global param
	}

	PatchedParamSet* patchedParams = paramManager->getPatchedParamSet();

	switch (p) {
	case params::GLOBAL_NONE:
		return PatchCableAcceptance::DISALLOWED;

	case params::LOCAL_VOLUME:
		return (
		           // No envelopes allowed to be patched to volume - this is hardcoded elsewhere
		           (s < PatchSource::ENVELOPE_0 || PatchSource::ENVELOPE_3 < s)
		           // Don't let the sidechain patch to local volume - it's supposed to go to global volume
		           && s != PatchSource::SIDECHAIN)
		           ? PatchCableAcceptance::ALLOWED
		           : PatchCableAcceptance::DISALLOWED;

	case params::LOCAL_OSC_A_PHASE_WIDTH:
		if (!synth_mode::oscTypeApplies(synthMode)) {
			return PatchCableAcceptance::DISALLOWED;
		}
		// if (getSynthMode() == SynthMode::FM || (sources[0].oscType != OscType::SQUARE && sources[0].oscType !=
		// OscType::JUNO60_SUBOSC)) return PatchCableAcceptance::DISALLOWED;
		break;
	case params::LOCAL_OSC_A_VOLUME:
		if (!synth_mode::sourceVolumeApplies(synthMode)) {
			return PatchCableAcceptance::DISALLOWED;
		}
	case params::LOCAL_OSC_A_PITCH_ADJUST:
		return (isSourceActiveEverDisregardingMissingSample(0, paramManager)) ? PatchCableAcceptance::ALLOWED
		                                                                      : PatchCableAcceptance::EDITABLE;

	case params::LOCAL_CARRIER_0_FEEDBACK:
		if (!synth_mode::hasCarrierFeedback(synthMode)) {
			return PatchCableAcceptance::DISALLOWED;
		}
		return (isSourceActiveEver(0, paramManager)
		        && paramEverAboveMinimum(params::LOCAL_CARRIER_0_FEEDBACK, paramManager))
		           ? PatchCableAcceptance::ALLOWED
		           : PatchCableAcceptance::EDITABLE;

	case params::LOCAL_OSC_B_PHASE_WIDTH:
		if (!synth_mode::oscTypeApplies(synthMode)) {
			return PatchCableAcceptance::DISALLOWED;
		}
		// if (getSynthMode() == SynthMode::FM || (sources[1].oscType != OscType::SQUARE && sources[1].oscType !=
		// OscType::JUNO60_SUBOSC)) return PatchCableAcceptance::DISALLOWED;
		break;
	case params::LOCAL_OSC_B_VOLUME:
		if (!synth_mode::sourceVolumeApplies(synthMode)) {
			return PatchCableAcceptance::DISALLOWED;
		}
	case params::LOCAL_OSC_B_PITCH_ADJUST:
		return (isSourceActiveEverDisregardingMissingSample(1, paramManager)) ? PatchCableAcceptance::ALLOWED
		                                                                      : PatchCableAcceptance::EDITABLE;

	case params::LOCAL_CARRIER_1_FEEDBACK:
		if (!synth_mode::hasCarrierFeedback(synthMode)) {
			return PatchCableAcceptance::DISALLOWED;
		}
		return (isSourceActiveEver(1, paramManager)
		        && paramEverAboveMinimum(params::LOCAL_CARRIER_1_FEEDBACK, paramManager))
		           ? PatchCableAcceptance::ALLOWED
		           : PatchCableAcceptance::EDITABLE;

	case params::LOCAL_NOISE_VOLUME:
		if (!synth_mode::hasNoise(synthMode)) {
			return PatchCableAcceptance::DISALLOWED;
		}
		return (paramEverAboveMinimum(params::LOCAL_NOISE_VOLUME, paramManager)) ? PatchCableAcceptance::ALLOWED
		                                                                         : PatchCableAcceptance::EDITABLE;

		// case params::LOCAL_RANGE:
		// return (rangeAdjustedParam != params::GLOBAL_NONE); // Ideally we'd also check whether the range-adjusted
		// param actually has something patched to it

	case params::LOCAL_LPF_FREQ:
	case params::LOCAL_LPF_MORPH:
	case params::LOCAL_LPF_RESONANCE:
		if (lpfMode == FilterMode::OFF) {
			return PatchCableAcceptance::DISALLOWED;
		}
		break;

	case params::LOCAL_HPF_FREQ:
	case params::LOCAL_HPF_MORPH:
	case params::LOCAL_HPF_RESONANCE:
		if (hpfMode == FilterMode::OFF) {
			return PatchCableAcceptance::DISALLOWED;
		}
		break;

	case params::LOCAL_MODULATOR_0_VOLUME:
	case params::LOCAL_MODULATOR_1_VOLUME:
		return modulatorCableAcceptance(p - params::LOCAL_MODULATOR_0_VOLUME, WarperControl::LEVEL, paramManager);
	case params::LOCAL_MODULATOR_0_PITCH_ADJUST:
	case params::LOCAL_MODULATOR_1_PITCH_ADJUST:
		return modulatorCableAcceptance(p - params::LOCAL_MODULATOR_0_PITCH_ADJUST, WarperControl::RATIO, paramManager);
	case params::LOCAL_MODULATOR_0_FEEDBACK:
	case params::LOCAL_MODULATOR_1_FEEDBACK:
		return modulatorCableAcceptance(p - params::LOCAL_MODULATOR_0_FEEDBACK, WarperControl::FEEDBACK, paramManager);
	case params::LOCAL_MODULATOR_0_PHASE_WIDTH:
	case params::LOCAL_MODULATOR_1_PHASE_WIDTH:
		return modulatorCableAcceptance(p - params::LOCAL_MODULATOR_0_PHASE_WIDTH, WarperControl::TIMBRE, paramManager);

	case params::GLOBAL_LFO_FREQ_1:
		return (lfoConfig[LFO1_ID].syncLevel == SYNC_LEVEL_NONE) ? PatchCableAcceptance::ALLOWED
		                                                         : PatchCableAcceptance::DISALLOWED;

	case params::GLOBAL_LFO_FREQ_2:
		return (lfoConfig[LFO3_ID].syncLevel == SYNC_LEVEL_NONE) ? PatchCableAcceptance::ALLOWED
		                                                         : PatchCableAcceptance::DISALLOWED;

		// Nothing may patch to post-fx volume. This is for manual control only. The sidechain patches to post-reverb
		// volume, and everything else patches to per-voice, "local" volume
	case params::GLOBAL_VOLUME_POST_FX:
		return PatchCableAcceptance::DISALLOWED;

	case params::LOCAL_PITCH_ADJUST:
		if (s == PatchSource::X) {
			return PatchCableAcceptance::DISALLOWED; // No patching X to pitch. This happens automatically.
		}
		break;

	case params::GLOBAL_VOLUME_POST_REVERB_SEND: // Only the sidechain can patch to here
		if (s != PatchSource::SIDECHAIN) {
			return PatchCableAcceptance::DISALLOWED;
		}
		break;

		// In a perfect world, we'd only allow patching to LFO rates if the LFO as a source is itself patched somewhere
		// usable
	}

	return PatchCableAcceptance::ALLOWED;
}

void Sound::noteOn(ModelStackWithThreeMainThings* modelStack, ArpeggiatorBase* arpeggiator, int32_t noteCodePreArp,
                   int16_t const* mpeValues, uint32_t sampleSyncLength, int32_t ticksLate, uint32_t samplesLate,
                   int32_t velocity, int32_t fromMIDIChannel, bool noteMightBeConstant) {

	ParamManagerForTimeline* paramManager = (ParamManagerForTimeline*)modelStack->paramManager;

	ModelStackWithSoundFlags* modelStackWithSoundFlags = modelStack->addSoundFlags();

	if (!(!synth_mode::sourceVolumeApplies(synthMode) || (modelStackWithSoundFlags->checkSourceEverActive(0))
	      || (modelStackWithSoundFlags->checkSourceEverActive(1))
	      || (paramEverAboveMinimum(params::LOCAL_NOISE_VOLUME, paramManager))
	      || VoiceNoteLocks::pendingTurnsOnASource(*this))) [[unlikely]] {
		return;
	}

	ArpeggiatorSettings* arpSettings = getArpSettings();
	if (arpSettings != nullptr) {
		arpSettings->updateParamsFromParamManager(paramManager);
	}

	getArpBackInTimeAfterSkippingRendering(arpSettings); // Have to do this before telling the arp to noteOn()

	ArpReturnInstruction instruction;
	instruction.sampleSyncLengthOn = sampleSyncLength;

	// We used to not have to worry about the arpeggiator if one-shot samples etc. But now that we support MPE, we do
	// need to keep track of all sounding notes, even one-shot ones, and the "arpeggiator" is where this is stored.
	// These will get left here even after the note has long gone (for sequenced notes anyway), but I can't actually
	// find any negative consequence of this, or need to ever remove them en masse.
	arpeggiator->noteOn(arpSettings, noteCodePreArp, velocity, &instruction, fromMIDIChannel, mpeValues);

	bool atLeastOneNoteOn = false;
	if (instruction.arpNoteOn != nullptr) {
		for (int32_t n = 0; n < ARP_MAX_INSTRUCTION_NOTES; n++) {
			if (instruction.arpNoteOn->noteCodeOnPostArp[n] == ARP_NOTE_NONE) {
				break;
			}
			atLeastOneNoteOn = true;

			// Starts its voice now, or in a later render if this one can't start any more
			DeferredNoteOns::startVoice(modelStackWithSoundFlags, *this,
			                            {
			                                .noteCodePreArp = noteCodePreArp,
			                                .noteCodePostArp = instruction.arpNoteOn->noteCodeOnPostArp[n],
			                                .velocity = instruction.arpNoteOn->velocity,
			                                .mpeValues = mpeValues,
			                                .sampleSyncLength = instruction.sampleSyncLengthOn,
			                                .ticksLate = ticksLate,
			                                .samplesLate = samplesLate,
			                                .fromMIDIChannel = fromMIDIChannel,
			                                .invertReversed = instruction.invertReversed,
			                                // With the arp on, the note it starts may be another held one
			                                .locks = instruction.arpNoteOn->locks,
			                                .noteMightBeConstant = noteMightBeConstant,
			                            });
			instruction.arpNoteOn->noteStatus[n] = ArpNoteStatus::PLAYING;
		}
	}
	if (!atLeastOneNoteOn) {
		// in the case of the arpeggiator not returning a note On (could happen if Note Probability evaluates to "don't
		// play") we must at least evaluate the render-skipping if the arpeggiator is ON
		if (arpSettings != nullptr && arpeggiator->hasAnyInputNotesActive() && arpSettings->mode != ArpMode::OFF) {
			reassessRenderSkippingStatus(modelStackWithSoundFlags);
		}
	}
}

void Sound::noteOff(ModelStackWithThreeMainThings* modelStack, ArpeggiatorBase* arpeggiator, int32_t noteCode) {
	ModelStackWithSoundFlags* modelStackWithSoundFlags = modelStack->addSoundFlags();
	ArpeggiatorSettings* arpSettings = getArpSettings();

	ArpReturnInstruction instruction;
	arpeggiator->noteOff(arpSettings, noteCode, &instruction);

	for (int32_t n = 0; n < ARP_MAX_INSTRUCTION_NOTES; n++) {
		if (instruction.glideNoteCodeOffPostArp[n] == ARP_NOTE_NONE) {
			break;
		}
		noteOffPostArpeggiator(modelStackWithSoundFlags, instruction.glideNoteCodeOffPostArp[n]);
	}
	for (int32_t n = 0; n < ARP_MAX_INSTRUCTION_NOTES; n++) {
		if (instruction.noteCodeOffPostArp[n] == ARP_NOTE_NONE) {
			break;
		}
		noteOffPostArpeggiator(modelStackWithSoundFlags, instruction.noteCodeOffPostArp[n]);
	}

	reassessRenderSkippingStatus(modelStackWithSoundFlags);
}

void Sound::updateLiveNoteLocks(uint16_t tag, int32_t param, int32_t value, ModelStackWithSoundFlags* modelStack) {
	if (tag == 0) {
		return;
	}
	// FM modulators skip their phase increments while off (Voice::calculatePhaseIncrements), as a knob turn up
	// from -inf would also recalculate (patchedParamPresetValueChanged)
	bool volume = param == params::LOCAL_MODULATOR_0_VOLUME || param == params::LOCAL_MODULATOR_1_VOLUME
	              || param == params::LOCAL_OSC_A_VOLUME || param == params::LOCAL_OSC_B_VOLUME;
	for (const ActiveVoice& voice : voices_) {
		if (voice->noteLocks.liveEditTag == tag && voice->noteLocks.set(param, value)) {
			voicesMayHaveNoteLocks = true;
			voice->patcher.performInitialPatching(*this, *modelStack->paramManager, &unpatchedVoiceValues);
			if (volume) {
				voice->calculatePhaseIncrements(modelStack);
			}
		}
	}
}

void Sound::noteOnPostArpeggiator(ModelStackWithSoundFlags* modelStack, int32_t noteCodePreArp, int32_t noteCodePostArp,
                                  int32_t velocity, int16_t const* mpeValues, uint32_t sampleSyncLength,
                                  int32_t ticksLate, uint32_t samplesLate, int32_t fromMIDIChannel,
                                  bool noteMightBeConstant) {
	const ActiveVoice* voiceToReuse = nullptr;
	const ActiveVoice* voiceForLegato = nullptr;

	auto* paramManager = static_cast<ParamManagerForTimeline*>(modelStack->paramManager);

	// If not polyphonic, stop any notes which are releasing, now
	if (!voices_.empty() && polyphonic != PolyphonyMode::POLY) [[unlikely]] {
		for (auto it = voices_.begin(); it != voices_.end();) {
			ActiveVoice& voice = *it;
			// if it's not MONO, and the envelope is not in release and we're allowing note tails, this is a legato
			// voice
			if (polyphonic != PolyphonyMode::MONO && voice->envelopes[0].state < EnvelopeStage::RELEASE
			    && allowNoteTails(modelStack, true)) {
				voiceForLegato = &voice;
				break;
			}

			// If no source can be a sample, or no active sources are samples, or still sounding after fast-release,
			// unassign
			bool needs_unassign = //<
			    !synth_mode::mayHaveResourceOscillators(synthMode)
			    || std::ranges::any_of(std::views::iota(0, kNumSources),
			                           [&](int32_t s) {
				                           return voice->noteLocks.sourceActiveCurrently(*this, s, paramManager)
				                                  && sources[s].oscType != OscType::SAMPLE;
			                           })
			    || (voice->envelopes[0].state != EnvelopeStage::FAST_RELEASE
			        && !voice->doFastRelease(SOFT_CULL_INCREMENT));

			if (needs_unassign) {
				if (voiceToReuse != nullptr) {
					// already found a voice we can reuse, discard the rest
					this->freeActiveVoice(voice, modelStack, false);
					it = voices_.erase(it);
					continue; // `it` increment happened on the line above, immediately continue the loop
				}
				voice->unassignStuff(false);
				voiceToReuse = &voice;
			}
			it++;
		}
	}

	if (polyphonic == PolyphonyMode::LEGATO && voiceForLegato) [[unlikely]] {
		Voice& legatoVoice = **voiceForLegato;
		// The new note's parameter locks (or lack of them) take over the gliding voice
		if (legatoVoice.noteLocks.takePending()) [[unlikely]] {
			voicesMayHaveNoteLocks = true;
			legatoVoice.patcher.performInitialPatching(*this, *modelStack->paramManager, &unpatchedVoiceValues);
		}
		legatoVoice.changeNoteCode(modelStack, noteCodePreArp, noteCodePostArp, fromMIDIChannel, mpeValues);
	}
	else {
		try {
			const ActiveVoice& voice = voiceToReuse != nullptr ? *voiceToReuse : this->acquireVoice();
			float envelopePositions[kNumEnvelopes];

			if (voiceToReuse != nullptr) [[unlikely]] {
				// The osc phases and stuff will remain
				for (int32_t e = 0; e < kNumEnvelopes; e++) {
					envelopePositions[e] = (*voiceToReuse)->envelopes[e].lastValue;
				}
			}
			else {
				// Since we potentially just added a voice where there were none before...
				reassessRenderSkippingStatus(modelStack);
				voice->randomizeOscPhases(*this);
			}

			if (sideChainSendLevel != 0) [[unlikely]] {
				AudioEngine::registerSideChainHit(sideChainSendLevel);
			}

			bool success =
			    voice->noteOn(modelStack, noteCodePreArp, noteCodePostArp, velocity, sampleSyncLength, ticksLate,
			                  samplesLate, voiceToReuse == nullptr, fromMIDIChannel, mpeValues, noteMightBeConstant);
			if (success) {
				if (voiceToReuse != nullptr) {
					for (int32_t e = 0; e < kNumEnvelopes; e++) {
						voice->envelopes[e].resumeAttack(envelopePositions[e], envelopeConfig[e]);
					}
				}
			}

			else {
				this->checkVoiceExists(voice, "E199");
				this->freeActiveVoice(voice, modelStack);
			}
		} catch (deluge::exception e) {
			// If we can't acquire a voice, we can't play the note
			return;
		}
	}

	lastNoteCode = noteCodePostArp; // Store for porta. We store that at both note-on and note-off.

	// Send midi out for sound drums
	if (outputMidiChannel != MIDI_CHANNEL_NONE) {
		int32_t outputNoteCode = noteCodePostArp;
		if (outputMidiNoteForDrum != MIDI_NOTE_NONE) {
			int32_t noteCodeDiff = noteCodePostArp - kNoteForDrum;
			outputNoteCode = outputMidiNoteForDrum + noteCodeDiff;
			if (outputNoteCode < 0) {
				outputNoteCode = 0;
			}
			else if (outputNoteCode > 127) {
				outputNoteCode = 127;
			}
		}
		midiEngine.sendNote(this, true, outputNoteCode, velocity, outputMidiChannel, 0);

		// If the note doesn't have a tail (for ONCE samples for example and if ARP is OFF), we will never get a noteOff
		// event to be called by the sequencer, so we need to "off" the note right now
		if (!allowNoteTails(modelStack, true)) {
			midiEngine.sendNote(this, false, outputNoteCode, kDefaultNoteOffVelocity, outputMidiChannel, 0);
		}
	}
}

void Sound::polyphonicExpressionEventOnChannelOrNote(int32_t newValue, int32_t expressionDimension,
                                                     int32_t channelOrNoteNumber,
                                                     MIDICharacteristic whichCharacteristic) {
	// Send midi if midi output enabled
	if (outputMidiChannel == MIDI_CHANNEL_NONE) {
		return;
	}
	// We only support mono or poly aftertouch at the moment (regular MIDI), not full MPE
	if (expressionDimension != 2) {
		return;
	}
	int32_t value7 = newValue >> 24;
	if (whichCharacteristic == MIDICharacteristic::CHANNEL) {
		// Channel aftertouch
		midiEngine.sendChannelAftertouch(this, outputMidiChannel, value7, kMIDIOutputFilterNoMPE);
	}
	// whichCharacteristic == MIDICharacteristic::NOTE
	else {
		// Polyphonic aftertouch
		if (getArp()->getArpType() == ArpType::DRUM) {
			// This is a sound drum (kit)
			ArpeggiatorForDrum* arpeggiator = (ArpeggiatorForDrum*)getArp();
			// Just one note is possible
			ArpNote arpNote = arpeggiator->active_note;
			for (int32_t n = 0; n < ARP_MAX_INSTRUCTION_NOTES; n++) {
				if (arpNote.noteCodeOnPostArp[n] == ARP_NOTE_NONE) {
					break;
				}
				midiEngine.sendPolyphonicAftertouch(this, outputMidiChannel, value7, arpNote.noteCodeOnPostArp[n],
				                                    kMIDIOutputFilterNoMPE);
			}
		}
		else if (getArp()->getArpType() == ArpType::SYNTH) {
			// This is a sound instrument (synth)
			Arpeggiator* arpeggiator = (Arpeggiator*)getArp();
			// Search for the note
			int32_t i = arpeggiator->notes.search(channelOrNoteNumber, GREATER_OR_EQUAL);
			if (i < arpeggiator->notes.getNumElements()) {
				ArpNote* arpNote = (ArpNote*)arpeggiator->notes.getElementAddress(i);
				for (int32_t n = 0; n < ARP_MAX_INSTRUCTION_NOTES; n++) {
					if (arpNote->noteCodeOnPostArp[n] == ARP_NOTE_NONE) {
						break;
					}
					midiEngine.sendPolyphonicAftertouch(this, outputMidiChannel, value7, arpNote->noteCodeOnPostArp[n],
					                                    kMIDIOutputFilterNoMPE);
				}
			}
		}
	}
}

void Sound::allNotesOff(ModelStackWithThreeMainThings* modelStack, ArpeggiatorBase* arpeggiator) {
	// Reset invertReversed flag so all voices get its reverse settings back to normal
	invertReversed = false;

	ModelStackWithSoundFlags* modelStackWithSoundFlags = modelStack->addSoundFlags();
	noteOffPostArpeggiator(modelStackWithSoundFlags, ALL_NOTES_OFF);

	arpeggiator->reset();
}

// noteCode = ALL_NOTES_OFF (default) means stop *any* voice, regardless of noteCode
void Sound::noteOffPostArpeggiator(ModelStackWithSoundFlags* modelStack, int32_t noteCode) {
	// A note-on for it that hasn't got its voice yet mustn't start now
	DeferredNoteOns::forgetNoteOff(this, noteCode);

	// Send midi note offs out for specific notes,
	// but only if the type of sound allows note tails (if not, note off was already sent right after its note on)
	if (outputMidiChannel != MIDI_CHANNEL_NONE && allowNoteTails(modelStack, true)) {
		if (noteCode == ALL_NOTES_OFF) {
			// We must send note offs for all active notes
			// so we will search for the current notes on postArp phase, if any

			// First any glide notes
			for (int32_t n = 0; n < ARP_MAX_INSTRUCTION_NOTES; n++) {
				if (getArp()->glideNoteCodeCurrentlyOnPostArp[n] == ARP_NOTE_NONE) {
					break;
				}
				int32_t outputNoteCode = getArp()->glideNoteCodeCurrentlyOnPostArp[n];
				if (outputMidiNoteForDrum != MIDI_NOTE_NONE) {
					// If note for drums is set then this is a SoundDrum and we must use the relative note code
					// (relative to kNoteForDrum)
					int32_t noteCodeDiff = outputNoteCode - kNoteForDrum;
					outputNoteCode = outputMidiNoteForDrum + noteCodeDiff;
					// Correct if out of bounds
					if (outputNoteCode < 0) {
						outputNoteCode = 0;
					}
					else if (outputNoteCode > 127) {
						outputNoteCode = 127;
					}
				}
				midiEngine.sendNote(this, false, outputNoteCode, kDefaultNoteOffVelocity, outputMidiChannel, 0);

				// The "voice" related code below will switch off the voice anyway, so it is safe to clean this flag so
				// we don't send two note offs if a normal noteOff or playback stop is received later
				getArp()->glideNoteCodeCurrentlyOnPostArp[n] = ARP_NOTE_NONE;
			}

			// Then any normal notes
			for (int32_t n = 0; n < ARP_MAX_INSTRUCTION_NOTES; n++) {
				if (getArp()->active_note.noteCodeOnPostArp[n] == ARP_NOTE_NONE) {
					break;
				}
				int32_t outputNoteCode = getArp()->active_note.noteCodeOnPostArp[n];
				if (outputMidiNoteForDrum != MIDI_NOTE_NONE) {
					// If note for drums is set then this is a SoundDrum and we must use the relative note code
					// (relative to kNoteForDrum)
					int32_t noteCodeDiff = outputNoteCode - kNoteForDrum;
					outputNoteCode = outputMidiNoteForDrum + noteCodeDiff;
					// Correct if out of bounds
					if (outputNoteCode < 0) {
						outputNoteCode = 0;
					}
					else if (outputNoteCode > 127) {
						outputNoteCode = 127;
					}
				}
				midiEngine.sendNote(this, false, outputNoteCode, kDefaultNoteOffVelocity, outputMidiChannel, 0);

				// The "voice" related code below will switch off the voice anyway, so it is safe to clean this flag so
				// we don't send two note offs if a normal noteOff or playback stop is received later
				getArp()->active_note.noteCodeOnPostArp[n] = ARP_NOTE_NONE;
				getArp()->active_note.noteStatus[n] = ArpNoteStatus::OFF;
			}
		}
		else {
			// We have an specific note code, so we'll directly use that.
			// This method has been called from the arp's noteOff so the handling of "noteCodeCurrentlyOnPostArp" has
			// already been done there
			int32_t outputNoteCode = noteCode;
			if (outputMidiNoteForDrum != MIDI_NOTE_NONE) {
				// If note for drums is set then this is a SoundDrum and we must use the relative note code
				// (relative to kNoteForDrum)
				int32_t noteCodeDiff = outputNoteCode - kNoteForDrum;
				outputNoteCode = outputMidiNoteForDrum + noteCodeDiff;
				// Correct if out of bounds
				if (outputNoteCode < 0) {
					outputNoteCode = 0;
				}
				else if (outputNoteCode > 127) {
					outputNoteCode = 127;
				}
			}
			midiEngine.sendNote(this, false, outputNoteCode, kDefaultNoteOffVelocity, outputMidiChannel, 0);
		}
	}
	if (outputMidiChannel != MIDI_CHANNEL_NONE && noteCode == ALL_NOTES_OFF) {
		// Besides all the previous specific note offs already sent, send also this special MIDI message,
		// just in case some other note is still playing and we didn't have track of it
		midiEngine.sendAllNotesOff(this, outputMidiChannel, kMIDIOutputFilterNoMPE);
	}

	if (voices_.empty()) {
		return;
	}

	ArpeggiatorSettings* arpSettings = getArpSettings();

	for (const ActiveVoice& voice : voices_) {
		if ((voice->noteCodeAfterArpeggiation == noteCode || noteCode == ALL_NOTES_OFF)
		    && voice->envelopes[0].state < EnvelopeStage::RELEASE) { // Don't bother if it's already "releasing"

			// MIDI sustain applies only to internal synth voices. ALL_NOTES_OFF (transport stop / panic)
			// must still release voices, even while the pedal is held.
			if (!isDrum() && sustainPedalDown && noteCode != ALL_NOTES_OFF) {
				voice->sustainDeferredNoteOff = true;
				continue;
			}

			// If we have actual arpeggiation, just switch off.
			if ((arpSettings != nullptr) && arpSettings->mode != ArpMode::OFF) {
				goto justSwitchOff;
			}

			// If we're in LEGATO or true-MONO mode and there's another note we can switch back to...
			if ((polyphonic == PolyphonyMode::LEGATO || polyphonic == PolyphonyMode::MONO) && !isDrum()
			    && allowNoteTails(modelStack)) { // If no note-tails (i.e. yes one-shot samples etc.), the
				                                 // Arpeggiator will be full of notes which
				// might not be active anymore, cos we were keeping track of them for MPE purposes.
				Arpeggiator* arpeggiator = &((SoundInstrument*)this)->arpeggiator;
				if (arpeggiator->hasAnyInputNotesActive()) {
					ArpNote* arpNote =
					    (ArpNote*)arpeggiator->notes.getElementAddress(arpeggiator->notes.getNumElements() - 1);
					int32_t newNoteCode = arpNote->inputCharacteristics[util::to_underlying(MIDICharacteristic::NOTE)];

					if (polyphonic == PolyphonyMode::LEGATO) {
						voice->changeNoteCode(
						    modelStack, newNoteCode, newNoteCode,
						    arpNote->inputCharacteristics[util::to_underlying(MIDICharacteristic::CHANNEL)],
						    arpNote->mpeValues);
						lastNoteCode = newNoteCode;
						// I think we could just return here, too?
					}
					else { // PolyphonyMode::MONO
						// Not through DeferredNoteOns: this retriggers the voice that's being released (it's reused
						// for the new note), so it's no extra voice, and waiting would leave a gap in a mono line. If
						// that note was itself still waiting for a voice, it's starting now instead
						DeferredNoteOns::forgetNoteOff(this, newNoteCode);
						noteOnPostArpeggiator(
						    modelStack, newNoteCode, newNoteCode,
						    arpeggiator->lastVelocity, // Interesting - I've made it keep the velocity of presumably the
						                               // note we just switched off. I must have decided that sounded
						                               // best? I think I vaguely remember.
						    arpNote->mpeValues, // ... We take the MPE values from the "keypress" associated with the
						                        // new note we'll sound, though.
						    0, 0, 0, arpNote->inputCharacteristics[util::to_underlying(MIDICharacteristic::CHANNEL)]);
						return;
					}
				}
				else {
					goto justSwitchOff;
				}
			}

			else {
justSwitchOff:
				voice->noteOff(modelStack);
			}
		}
	}
}

bool Sound::allowNoteTails(ModelStackWithSoundFlags* modelStack, bool disregardSampleLoop) {
	// Return yes unless all active sources are play-once samples, or envelope 0 has no sustain

	// If arp on, then definitely yes
	ArpeggiatorSettings* arpSettings = getArpSettings((InstrumentClip*)modelStack->getTimelineCounterAllowNull());
	if ((arpSettings != nullptr) && arpSettings->mode != ArpMode::OFF) {
		return true;
	}

	// If no sustain ever, we definitely can't have tails
	if (!envelopeHasSustainEver(0, (ParamManagerForTimeline*)modelStack->paramManager)) {
		return false;
	}

	// After that if there can be no samples or there's some noise, we definitely can have tails
	if (!synth_mode::allowsSampleOscillators(synthMode)
	    || modelStack->paramManager->getPatchedParamSet()->params[params::LOCAL_NOISE_VOLUME].containsSomething(
	        -2147483648)) {
		return true;
	}

	// If we still don't know, just check there's at least one active oscillator that isn't a one-shot sample without a
	// loop-end point
	bool anyActiveSources = false;
	for (int32_t s = 0; s < kNumSources; s++) {
		bool sourceEverActive = modelStack->checkSourceEverActiveDisregardingMissingSample(s);

		anyActiveSources = sourceEverActive || anyActiveSources;

		if (sourceEverActive
		    && (sources[s].oscType != OscType::SAMPLE || sources[s].repeatMode != SampleRepeatMode::ONCE
		        || (!disregardSampleLoop && sources[s].hasAnyLoopEndPoint()))) {
			return true;
		}
	}

	return !anyActiveSources;
}

int32_t Sound::hasAnyTimeStretchSyncing(ParamManagerForTimeline* paramManager, bool getSampleLength, int32_t note) {

	if (!synth_mode::mayHaveResourceOscillators(synthMode)) {
		return 0;
	}

	for (int32_t s = 0; s < kNumSources; s++) {

		bool sourceEverActive = s ? isSourceActiveEver(1, paramManager) : isSourceActiveEver(0, paramManager);

		if (sourceEverActive && sources[s].oscType == OscType::SAMPLE
		    && sources[s].repeatMode == SampleRepeatMode::STRETCH) {
			if (getSampleLength) {
				return sources[s].getLengthInSamplesAtSystemSampleRate(note + transpose, true);
			}
			return 1;
		}
	}

	return 0;
}

// Returns sample length in samples
int32_t Sound::hasCutOrLoopModeSamples(ParamManagerForTimeline* paramManager, int32_t note, bool* anyLooping) {

	if (!synth_mode::mayHaveResourceOscillators(synthMode)) {
		return 0;
	}

	if (isNoiseActiveEver(paramManager)) {
		return 0;
	}

	int32_t maxLength = 0;
	if (anyLooping) {
		*anyLooping = false;
	}

	for (int32_t s = 0; s < kNumSources; s++) {
		bool sourceEverActive = s ? isSourceActiveEver(1, paramManager) : isSourceActiveEver(0, paramManager);
		if (!sourceEverActive) {
			continue;
		}

		if (sources[s].oscType != OscType::SAMPLE) {
			return 0;
		}
		else if (sources[s].repeatMode == SampleRepeatMode::CUT || isLoopingRepeatMode(sources[s].repeatMode)) {

			if (anyLooping && isLoopingRepeatMode(sources[s].repeatMode)) {
				*anyLooping = true;
			}
			int32_t length = sources[s].getLengthInSamplesAtSystemSampleRate(note);

			// TODO: need a bit here to take into account the fact that the note pitch may well have lengthened or
			// shortened the sample

			maxLength = std::max(maxLength, length);
		}
	}

	return maxLength;
}

bool Sound::hasCutModeSamples(ParamManagerForTimeline* paramManager) {

	if (!synth_mode::mayHaveResourceOscillators(synthMode)) {
		return false;
	}

	if (isNoiseActiveEver(paramManager)) {
		return false;
	}

	for (int32_t s = 0; s < kNumSources; s++) {
		bool sourceEverActive = s ? isSourceActiveEver(1, paramManager) : isSourceActiveEver(0, paramManager);
		if (!sourceEverActive) {
			continue;
		}

		if (sources[s].oscType != OscType::SAMPLE || !sources[s].hasAtLeastOneAudioFileLoaded()
		    || sources[s].repeatMode != SampleRepeatMode::CUT) {
			return false;
		}
	}

	return true;
}

bool Sound::allowsVeryLateNoteStart(InstrumentClip* clip, ParamManagerForTimeline* paramManager) {

	// If arpeggiator, we can always start very late
	ArpeggiatorSettings* arpSettings = getArpSettings(clip);
	if ((arpSettings != nullptr) && arpSettings->mode != ArpMode::OFF) {
		return true;
	}

	if (!synth_mode::mayHaveResourceOscillators(synthMode)) {
		return false;
	}

	// Basically, if any wave-based oscillators active, or one-shot samples, that means no not allowed
	for (int32_t s = 0; s < kNumSources; s++) {

		bool sourceEverActive = s ? isSourceActiveEver(1, paramManager) : isSourceActiveEver(0, paramManager);
		if (!sourceEverActive) {
			continue;
		}

		switch (sources[s].oscType) {

		// Sample - generally ok, but not if one-shot
		case OscType::SAMPLE:
			if (sources[s].repeatMode == SampleRepeatMode::ONCE || !sources[s].hasAtLeastOneAudioFileLoaded()) {
				return false; // Not quite sure why the must-be-loaded requirement - maybe something would break if it
				              // tried to do a late start otherwise?
			}
			break;

		// Input - ok
		case OscType::INPUT_L:
		case OscType::INPUT_R:
		case OscType::INPUT_STEREO:
			break;

		// Wave-based - instant fail!
		default:
			return false;
		}
	}

	return true;
}

bool Sound::paramEverAboveMinimum(int32_t p, ParamManager* paramManager) const {
	return valueEverAboveMinimum(p, paramManager) || paramManager->getPatchCableSet()->hasAdditiveUnipolarCableTo(p);
}

bool Sound::paramCurrentlyAboveMinimum(int32_t p, ParamManagerForTimeline* paramManager) {
	const bool above = volumesOn != 0 && volumeBit(p) != 0 && paramLPF.p != p
	                       ? (volumesOn & volumeBit(p)) != 0
	                       : getSmoothedPatchedParamValue(p, *paramManager) != -2147483648;
	return above || paramManager->getPatchCableSet()->hasAdditiveUnipolarCableTo(p);
}

bool Sound::isSourceActiveCurrently(int32_t s, ParamManagerForTimeline* paramManager) {
	return (!synth_mode::sourceVolumeApplies(synthMode)
	        || paramCurrentlyAboveMinimum(params::LOCAL_OSC_A_VOLUME + s, paramManager))
	       && (!synth_mode::mayHaveResourceOscillators(synthMode) || sources[s].oscType != OscType::SAMPLE
	           || sources[s].hasAtLeastOneAudioFileLoaded());
}

bool Sound::isSourceActiveEverDisregardingMissingSample(int32_t s, ParamManager* paramManager) {
	return (!synth_mode::sourceVolumeApplies(synthMode)
	        || paramEverAboveMinimum(params::LOCAL_OSC_A_VOLUME + s, paramManager)
	        || renderingOscillatorSyncEver(paramManager));
}

bool Sound::isSourceActiveEver(int32_t s, ParamManager* paramManager) {
	return isSourceActiveEverDisregardingMissingSample(s, paramManager)
	       && (!synth_mode::mayHaveResourceOscillators(synthMode) || sources[s].oscType != OscType::SAMPLE
	           || sources[s].hasAtLeastOneAudioFileLoaded());
}

bool Sound::isNoiseActiveEver(ParamManagerForTimeline* paramManager) {
	return (synth_mode::hasNoise(synthMode) && paramEverAboveMinimum(params::LOCAL_NOISE_VOLUME, paramManager));
}

bool Sound::renderingOscillatorSyncCurrently(ParamManagerForTimeline* paramManager) {
	if (!oscillatorSync) {
		return false;
	}
	if (!synth_mode::allowsOscSync(synthMode)) {
		return false;
	}
	return (paramCurrentlyAboveMinimum(params::LOCAL_OSC_B_VOLUME, paramManager)
	        || !synth_mode::sourceVolumeApplies(synthMode));
}

bool Sound::renderingOscillatorSyncEver(ParamManager* paramManager) {
	if (!oscillatorSync) {
		return false;
	}
	if (!synth_mode::allowsOscSync(synthMode)) {
		return false;
	}
	return (paramEverAboveMinimum(params::LOCAL_OSC_B_VOLUME, paramManager)
	        || !synth_mode::sourceVolumeApplies(synthMode));
}

void Sound::sampleZoneChanged(MarkerType markerType, int32_t s, ModelStackWithSoundFlags* modelStack) {
	if (voices_.empty()) {
		return;
	}

	if (sources[s].sampleControls.isCurrentlyReversed()) {
		markerType = static_cast<MarkerType>(kNumMarkerTypes - 1 - util::to_underlying(markerType));
	}

	for (auto it = voices_.begin(); it != voices_.end();) {
		const ActiveVoice& voice = *it;
		bool still_going = voice->sampleZoneChanged(modelStack, s, markerType);
		if (still_going) {
			it++;
			continue;
		}
		this->checkVoiceExists(voice, "E200");
		this->freeActiveVoice(voice, modelStack, false);
		it = voices_.erase(it);
	}
}

// Unlike most functions, this one accepts modelStack as NULL, because when unassigning all voices e.g. on song swap, we
// won't have it.
void Sound::reassessRenderSkippingStatus(ModelStackWithSoundFlags* modelStack, bool shouldJustCutModFX) {

	// TODO: should get the caller to provide this, cos they usually already have it. In fact, should put this on the
	// ModelStack, cos many deeper-nested functions called by this one need it too!
	ArpeggiatorSettings* arpSettings = getArpSettings();

	// A note still waiting for a voice doesn't need us rendering: DeferredNoteOns starts it, and the new voice takes us
	// out of render-skipping
	bool skippingStatusNow =
	    (voices_.empty() && (delay.repeatsUntilAbandon == 0u) && !stutterer.isStuttering(this)
	     && ((arpSettings == nullptr) || !getArp()->hasAnyInputNotesActive() || arpSettings->mode == ArpMode::OFF));

	if (skippingStatusNow != skippingRendering) {

		if (skippingStatusNow) {

			// We wanna start, skipping, but if MOD fx or the compressor are on...
			int32_t waitSamples = getSamplesUntilFXTailsEnd(modFXType_);
			if (waitSamples != 0) {

				// If we didn't start the wait-time yet, start it now
				if (!startSkippingRenderingAtTime) {

					// But wait, first, maybe we actually have just been instructed to cut the MODFX tail
					if (shouldJustCutModFX) {
doCutModFXTail:
						clearModFXMemory();
						goto yupStartSkipping;
					}

					startSkippingRenderingAtTime = AudioEngine::audioSampleTimer + waitSamples;
				}

				// Or if already waiting, see if the wait is over yet
				else {
					if ((int32_t)(AudioEngine::audioSampleTimer - startSkippingRenderingAtTime) >= 0) {
						startSkippingRenderingAtTime = 0;
						goto yupStartSkipping;
					}

					// Ok, we wanted to check that before manually cutting the MODFX tail, to save time, but that's
					// still an option...
					if (shouldJustCutModFX) {
						goto doCutModFXTail;
					}
				}
			}
			else {
yupStartSkipping:
				startSkippingRendering(modelStack);
			}
		}
		else {
			stopSkippingRendering(arpSettings);
		}
	}

	else {
		startSkippingRenderingAtTime = 0;
	}
}

void Sound::getThingWithMostReverb(Sound** soundWithMostReverb, ParamManager** paramManagerWithMostReverb,
                                   GlobalEffectableForClip** globalEffectableWithMostReverb,
                                   int32_t* highestReverbAmountFound, ParamManagerForTimeline* paramManager) {

	PatchedParamSet* patchedParams = paramManager->getPatchedParamSet();
	if (!patchedParams->params[params::GLOBAL_REVERB_AMOUNT].isAutomated()
	    && patchedParams->params[params::GLOBAL_REVERB_AMOUNT].containsSomething(-2147483648)) {

		// We deliberately don't use the LPF'ed param here
		int32_t reverb_here = paramManager->getPatchedValueForRender(params::GLOBAL_REVERB_AMOUNT);
		if (*highestReverbAmountFound < reverb_here) {
			*highestReverbAmountFound = reverb_here;
			*soundWithMostReverb = this;
			*paramManagerWithMostReverb = paramManager;
			*globalEffectableWithMostReverb = nullptr;
		}
	}
}

// fromAutomation means whether the changes was caused by automation playing back - as opposed to the user turning the
// knob right now
void Sound::notifyValueChangeViaLPF(int32_t p, bool shouldDoParamLPF, ModelStackWithThreeMainThings const* modelStack,
                                    int32_t oldValue, int32_t newValue, bool fromAutomation) {

	if (skippingRendering) {
		goto dontDoLPF;
	}

	if (!shouldDoParamLPF) {
		// If param LPF was active for this param, stop it
		if (paramLPF.p == p) {
			paramLPF.p = PARAM_LPF_OFF;
		}
		goto dontDoLPF;
	}

	// If doing param LPF
	if (params::paramNeedsLPF(p, fromAutomation)) {

		// If the param LPF was already busy...
		if (paramLPF.p != PARAM_LPF_OFF) {
			// If it was a different param, tell it to stop so that we can have it
			if (paramLPF.p != p) {
				char modelStackMemory[MODEL_STACK_MAX_SIZE];
				copyModelStack(modelStackMemory, modelStack, sizeof(ModelStackWithThreeMainThings));
				ModelStackWithThreeMainThings* modelStackCopy = (ModelStackWithThreeMainThings*)modelStackMemory;

				stopParamLPF(modelStackCopy->addSoundFlags());
			}

			// Otherwise, keep its current state, and just tell it it's going somewhere new
			else {
				goto changeWhereParamLPFGoing;
			}
		}

		paramLPF.currentValue = oldValue;

changeWhereParamLPFGoing:
		paramLPF.p = p;
	}

	// Or if not doing param LPF
	else {
dontDoLPF:
		char modelStackMemory[MODEL_STACK_MAX_SIZE];
		copyModelStack(modelStackMemory, modelStack, sizeof(ModelStackWithThreeMainThings));
		ModelStackWithThreeMainThings* modelStackCopy = (ModelStackWithThreeMainThings*)modelStackMemory;

		patchedParamPresetValueChanged(p, modelStackCopy->addSoundFlags(), oldValue, newValue);
	}
}

void Sound::doParamLPF(int32_t numSamples, ModelStackWithSoundFlags* modelStack) {
	if (paramLPF.p == PARAM_LPF_OFF) {
		return;
	}

	int32_t oldValue = paramLPF.currentValue;

	int32_t diff = (modelStack->paramManager->getPatchedValueForRender(paramLPF.p) >> 8) - (oldValue >> 8);

	if (diff == 0) {
		stopParamLPF(modelStack);
	}
	else {
		int32_t amountToAdd = diff * numSamples;
		paramLPF.currentValue += amountToAdd;
		// patchedParamPresetValueChanged(paramLPF.p, notifySound, oldValue, paramLPF.currentValue);
		patchedParamPresetValueChanged(paramLPF.p, modelStack, oldValue, paramLPF.currentValue);
	}
}

// Unusually, modelStack may be supplied as NULL, because when unassigning all voices e.g. on song swap, we won't have
// it.
void Sound::stopParamLPF(ModelStackWithSoundFlags* modelStack) {
	bool wasActive = paramLPF.p != PARAM_LPF_OFF;
	if (wasActive) {
		int32_t p = paramLPF.p;
		paramLPF.p = PARAM_LPF_OFF; // Must do this first, because the below call will involve the Sound calling us back
		                            // for the current value
		if (modelStack) {
			patchedParamPresetValueChanged(p, modelStack, paramLPF.currentValue,
			                               modelStack->paramManager->getPatchedValueForRender(p));
		}
	}
}

void Sound::startArpNoteOns(ModelStackWithSoundFlags* modelStack, ArpReturnInstruction const& instruction) {
	ArpNote* arpNote = instruction.arpNoteOn;
	if (arpNote == nullptr) {
		return;
	}
	for (int32_t n = 0; n < ARP_MAX_INSTRUCTION_NOTES; n++) {
		if (arpNote->noteCodeOnPostArp[n] == ARP_NOTE_NONE) {
			break;
		}
		DeferredNoteOns::startVoice(
		    modelStack, *this,
		    {
		        .noteCodePreArp = arpNote->inputCharacteristics[util::to_underlying(MIDICharacteristic::NOTE)],
		        .noteCodePostArp = arpNote->noteCodeOnPostArp[n],
		        .velocity = arpNote->velocity,
		        .mpeValues = arpNote->mpeValues,
		        .sampleSyncLength = instruction.sampleSyncLengthOn,
		        .ticksLate = 0,
		        .samplesLate = 0,
		        .fromMIDIChannel = arpNote->inputCharacteristics[util::to_underlying(MIDICharacteristic::CHANNEL)],
		        .invertReversed = instruction.invertReversed,
		        // The locks of the sequenced note that's holding this arp note
		        .locks = arpNote->locks,
		    });
		arpNote->noteStatus[n] = ArpNoteStatus::PLAYING;
	}
}

namespace {

// Which of a sound's effects its params have on, in the note each of its param sets keeps
// (ParamCollection::noteValues()), so that finding they're all off takes no reading of the params themselves
constexpr uint8_t kNoted = 1 << 7;
enum UnpatchedOn : uint8_t { DISTORTION_ON = 1, EQ_ON = 2, SATURATION_ON = 4, COMPRESSOR_ON = 8 };
enum PatchedOn : uint8_t { LPF_ON = 1, HPF_ON = 2, PAN_ON = 4, VOLUMES_ON = 8 }; // The volumes' bits start there

bool anyAutomated(const ParamCollectionSummary& summary, uint64_t params) {
	return ((summary.whichParamsAreAutomated[0] & static_cast<uint32_t>(params))
	        | (summary.whichParamsAreAutomated[1] & static_cast<uint32_t>(params >> 32)))
	       != 0;
}

template <typename LookAt>
uint8_t notedValues(const ParamCollectionSummary& summary, const ParamRenderValues& values, uint64_t paramsLookedAt,
                    LookAt lookAt) {
	if (anyAutomated(summary, paramsLookedAt)) [[unlikely]] {
		return lookAt(values);
	}
	uint8_t note = summary.paramCollection->valuesNote();
	if (note == 0) [[unlikely]] {
		note = lookAt(values) | kNoted;
		summary.paramCollection->noteValues(note);
	}
	return note;
}

template <typename... Params>
constexpr uint64_t paramBits(Params... p) {
	return ((uint64_t{1} << p) | ...);
}

[[gnu::noinline]] uint8_t lookAtUnpatched(const ParamRenderValues& values) {
	uint8_t on = 0;
	if (ModControllableAudio::isBitcrushingEnabled(values.get(params::UNPATCHED_BITCRUSHING))
	    || ModControllableAudio::isSRREnabled(values.get(params::UNPATCHED_SAMPLE_RATE_REDUCTION))) {
		on |= DISTORTION_ON;
	}
	if (values.get(params::UNPATCHED_BASS) != 0 || values.get(params::UNPATCHED_TREBLE) != 0) {
		on |= EQ_ON;
	}
	if (values.get(params::UNPATCHED_SATURATION) != deluge::dsp::smooth::saturation::Ramp::kOff) {
		on |= SATURATION_ON;
	}
	if (values.get(params::UNPATCHED_COMPRESSOR_THRESHOLD) > 0) {
		on |= COMPRESSOR_ON;
	}
	return on;
}
constexpr uint64_t kUnpatchedLookedAt =
    paramBits(params::UNPATCHED_BITCRUSHING, params::UNPATCHED_SAMPLE_RATE_REDUCTION, params::UNPATCHED_BASS,
              params::UNPATCHED_TREBLE, params::UNPATCHED_SATURATION, params::UNPATCHED_COMPRESSOR_THRESHOLD);

bool lpfIsOn(q31_t freq, q31_t morph) {
	return freq < 0x7FFFFFD2 || morph > std::numeric_limits<q31_t>::min();
}
bool hpfIsOn(q31_t freq, q31_t morph) {
	return freq != std::numeric_limits<q31_t>::min() || morph > std::numeric_limits<q31_t>::min();
}

[[gnu::noinline]] uint8_t lookAtPatched(const ParamRenderValues& values) {
	uint8_t on = 0;
	if (lpfIsOn(values.get(params::LOCAL_LPF_FREQ), values.get(params::LOCAL_LPF_MORPH))) {
		on |= LPF_ON;
	}
	if (hpfIsOn(values.get(params::LOCAL_HPF_FREQ), values.get(params::LOCAL_HPF_MORPH))) {
		on |= HPF_ON;
	}
	if ((values.get(params::LOCAL_PAN) >> 1) != 0) {
		on |= PAN_ON;
	}
	for (int32_t p : {params::LOCAL_OSC_A_VOLUME, params::LOCAL_OSC_B_VOLUME, params::LOCAL_NOISE_VOLUME}) {
		if (values.get(p) != std::numeric_limits<q31_t>::min()) {
			on |= Sound::volumeBit(p) * VOLUMES_ON;
		}
	}
	return on;
}
constexpr uint64_t kSourceVolumes =
    paramBits(params::LOCAL_OSC_A_VOLUME, params::LOCAL_OSC_B_VOLUME, params::LOCAL_NOISE_VOLUME);
constexpr uint64_t kPatchedLookedAt = paramBits(params::LOCAL_LPF_FREQ, params::LOCAL_LPF_MORPH, params::LOCAL_HPF_FREQ,
                                                params::LOCAL_HPF_MORPH, params::LOCAL_PAN)
                                      | kSourceVolumes;

} // namespace

void Sound::render(ModelStackWithThreeMainThings* modelStack, std::span<StereoSample> output, int32_t* reverbBuffer,
                   int32_t sideChainHitPending, int32_t reverbAmountAdjust, bool shouldLimitDelayFeedback,
                   int32_t pitchAdjust, SampleRecorder* recorder) {

	if (skippingRendering) {
		compressor.gainReduction = 0;
		keosLimiterGainL = 1 << 30;
		keosLimiterGainR = 1 << 30;
		keosChorusWr = 0;
		keosChorusPhase = 0.0f;
		keosChorusWasOff = true; // the rings' contents are stale; the next rendered block zeroes them before reading
		keosDelayWr = 0;
		keosDelayFade = 1 << 30;
		keosDelayWasOff = true; // the ring's contents are stale; the next engage zeroes them
		return;
	}

	ParamManagerForTimeline* paramManager = (ParamManagerForTimeline*)modelStack->paramManager;

	// Do global LFO
	if (paramManager->getPatchCableSet()->isSourcePatchedToSomething(PatchSource::LFO_GLOBAL_1)) {
		const auto patchSourceLFOGlobalUnderlying = util::to_underlying(PatchSource::LFO_GLOBAL_1);

		int32_t old = globalSourceValues[patchSourceLFOGlobalUnderlying];
		// TODO: We don't really need to recompute phase increment unless rate, sync, or
		// playbackHandler.getTimePerInternalTickInverse() has changed. Rate and sync changes
		// already cause a resync. Maybe tempo changes do too? If so, this could be part of
		// the resync logic. Note: same issue exists with LFO2 now that it supports sync.
		globalSourceValues[patchSourceLFOGlobalUnderlying] = globalLFO1.render(
		    output.size(), lfoConfig[LFO1_ID], getGlobalLFOPhaseIncrement(LFO1_ID, params::GLOBAL_LFO_FREQ_1));
		uint32_t anyChange = (old != globalSourceValues[patchSourceLFOGlobalUnderlying]);
		sourcesChanged |= anyChange << patchSourceLFOGlobalUnderlying;
	}
	if (paramManager->getPatchCableSet()->isSourcePatchedToSomething(PatchSource::LFO_GLOBAL_2)) {
		const auto patchSourceLFOGlobalUnderlying = util::to_underlying(PatchSource::LFO_GLOBAL_2);

		int32_t old = globalSourceValues[patchSourceLFOGlobalUnderlying];
		// TODO: We don't really need to recompute phase increment unless rate, sync, or
		// playbackHandler.getTimePerInternalTickInverse() has changed. Rate and sync changes
		// already cause a resync. Maybe tempo changes do too? If so, this could be part of
		// the resync logic. Note: same issue exists with LFO2 now that it supports sync.
		globalSourceValues[patchSourceLFOGlobalUnderlying] = globalLFO3.render(
		    output.size(), lfoConfig[LFO3_ID], getGlobalLFOPhaseIncrement(LFO3_ID, params::GLOBAL_LFO_FREQ_2));
		uint32_t anyChange = (old != globalSourceValues[patchSourceLFOGlobalUnderlying]);
		sourcesChanged |= anyChange << patchSourceLFOGlobalUnderlying;
	}

	for (int s = 0; s < kNumSources; s++) {
		if (sources[s].oscType == OscType::DX7 and sources[s].dxPatch) {
			sources[s].dxPatch->computeLfo(output.size());
		}
	}

	// Do sidechain
	if (paramManager->getPatchCableSet()->isSourcePatchedToSomething(PatchSource::SIDECHAIN)) {
		if (sideChainHitPending) {
			sidechain.registerHit(sideChainHitPending);
		}

		const auto patchSourceSidechainUnderlying = util::to_underlying(PatchSource::SIDECHAIN);

		int32_t old = globalSourceValues[patchSourceSidechainUnderlying];
		globalSourceValues[patchSourceSidechainUnderlying] = sidechain.render(
		    output.size(), paramManager->getUnpatchedValueForRender(params::UNPATCHED_SIDECHAIN_SHAPE));
		uint32_t anyChange = (old != globalSourceValues[patchSourceSidechainUnderlying]);
		sourcesChanged |= anyChange << patchSourceSidechainUnderlying;
	}

	// Perform the actual patching
	if (sourcesChanged) {
		patcher.performPatching(sourcesChanged, *this, *paramManager);
	}

	// Setup some reverb-related stuff
	int32_t reverbSendAmount =
	    multiply_32x32_rshift32_rounded(reverbAmountAdjust,
	                                    paramFinalValues[params::GLOBAL_REVERB_AMOUNT - params::FIRST_GLOBAL])
	    << 5;

	ModelStackWithSoundFlags* modelStackWithSoundFlags = modelStack->addSoundFlags();

	// Arpeggiator

	ArpeggiatorSettings* arpSettings = getArpSettings();
	if (arpSettings != nullptr && arpSettings->mode != ArpMode::OFF) {
		ArpReturnInstruction instruction;
		// Only the arp reads these here. With it off, noteOn() refreshes them before it uses them, so don't touch
		// them (cold memory) every render
		arpSettings->updateParamsFromParamManager(paramManager);
		uint32_t gate_threshold =
		    static_cast<uint32_t>(paramManager->getUnpatchedValueForRender(params::UNPATCHED_ARP_GATE)) + 2147483648;
		uint32_t phaseIncrement =
		    arpSettings->getPhaseIncrement(paramFinalValues[params::GLOBAL_ARP_RATE - params::FIRST_GLOBAL]);

		getArp()->render(arpSettings, &instruction, static_cast<int32_t>(output.size()), gate_threshold,
		                 phaseIncrement);

		bool atLeastOneOff = false;
		for (int32_t n = 0; n < ARP_MAX_INSTRUCTION_NOTES; n++) {
			if (instruction.glideNoteCodeOffPostArp[n] == ARP_NOTE_NONE) {
				break;
			}
			atLeastOneOff = true;
			noteOffPostArpeggiator(modelStackWithSoundFlags, instruction.glideNoteCodeOffPostArp[n]);
		}
		for (int32_t n = 0; n < ARP_MAX_INSTRUCTION_NOTES; n++) {
			if (instruction.noteCodeOffPostArp[n] == ARP_NOTE_NONE) {
				break;
			}
			atLeastOneOff = true;
			noteOffPostArpeggiator(modelStackWithSoundFlags, instruction.noteCodeOffPostArp[n]);
		}
		if (atLeastOneOff) {
			invertReversed = false;
		}
		startArpNoteOns(modelStackWithSoundFlags, instruction);
	}

	// Which effects are on, before anything else is done about them: one that's off costs no more than this, but for
	// putting it away the first time
	const auto patchedValues = paramManager->patchedRenderValues();
	const auto unpatchedValues = paramManager->unpatchedRenderValues();
	const uint8_t unpatchedOn =
	    notedValues(*paramManager->getUnpatchedParamSetSummary(), unpatchedValues, kUnpatchedLookedAt, lookAtUnpatched);
	const uint8_t patchedOn =
	    notedValues(*paramManager->getPatchedParamSetSummary(), patchedValues, kPatchedLookedAt, lookAtPatched);
	const int32_t delayFeedback = paramFinalValues[params::GLOBAL_DELAY_FEEDBACK - params::FIRST_GLOBAL];

	EffectStages effectsOn;
	effectsOn.set(EffectStage::DISTORTION, (unpatchedOn & DISTORTION_ON) != 0);
	effectsOn.set(EffectStage::MOD_FX, modFXType_ != ModFXType::NONE);
	effectsOn.set(EffectStage::EQ, (unpatchedOn & EQ_ON) != 0);
	effectsOn.set(EffectStage::STUTTER, stutterer.isStuttering(this));
	effectsOn.set(EffectStage::WIDTH, stereoWidth != 0);
	effectsOn.set(EffectStage::SATURATION, (unpatchedOn & SATURATION_ON) != 0 && smoothDistortion());
	effectsOn.set(EffectStage::COMPRESSOR, (unpatchedOn & COMPRESSOR_ON) != 0);

	// The delay, if it's on or was, as it goes by whether it has the memory and anything to repeat
	Delay::State delayWorkingState{};
	if (Delay::isOnAtFeedback(delayFeedback) || effectsLastTime.has(EffectStage::DELAY)) {
		delayWorkingState.delayFeedbackAmount =
		    shouldLimitDelayFeedback ? std::min(delayFeedback, (q31_t)(1 << 30) - (1 << 26)) : delayFeedback;
		delayWorkingState.userDelayRate = paramFinalValues[params::GLOBAL_DELAY_RATE - params::FIRST_GLOBAL];
		delayWorkingState.analog_saturation = 8;
		uint32_t timePerTickInverse = playbackHandler.getTimePerInternalTickInverse(true);
		delay.setupWorkingState(delayWorkingState, timePerTickInverse, !voices_.empty());
		effectsOn.set(EffectStage::DELAY, delayWorkingState.doDelay);
	}

	if (const EffectStages stopped = effectsLastTime.without(effectsOn); stopped.any()) [[unlikely]] {
		if (stopped.has(EffectStage::DISTORTION)) {
			sampleRateReductionOnLastTime = false;
		}
		if (stopped.has(EffectStage::SATURATION)) {
			// So that it doesn't ramp from this drive when it's next on
			saturationRamp.update(deluge::dsp::smooth::saturation::Ramp::kOff, kSoundUnit);
		}
		if (stopped.has(EffectStage::COMPRESSOR)) {
			compressor.setThreshold(unpatchedValues.get(params::UNPATCHED_COMPRESSOR_THRESHOLD));
			compressor.reset();
		}
	}
	if (effectsOn.has(EffectStage::MOD_FX) && !effectsLastTime.has(EffectStage::MOD_FX)) [[unlikely]] {
		modfx.noteInput(true, 0); // How long it had been without any, when it was last on, says nothing now
	}
	effectsLastTime = effectsOn;

	// Union of the params locked by this Sound's voices' notes. Some per-voice params are also gated at Sound level
	// on the knob value (is the filter on, is pan applied per voice) - a lock has to open those gates for its voice.
	uint64_t lockedParams = 0;
	if (voicesMayHaveNoteLocks) [[unlikely]] {
		for (ActiveVoice& voice : voices_) {
			lockedParams |= voice->noteLocks.mask();
		}
		voicesMayHaveNoteLocks = (lockedParams != 0);
	}

	// Render each voice into a local buffer here
	bool voice_rendered_in_stereo = renderingVoicesInStereo(modelStackWithSoundFlags)
	                                || ((lockedParams & VoiceNoteLocks::kStereo) && AudioEngine::renderInStereo);

	// FIXME(@stellar-aria): if we have simulataneous sounds rendering, they'll overwrite
	// each other in this buffer. It probably should be object or thread-local
	alignas(CACHE_LINE_SIZE) static q31_t sound_memory[SSI_TX_BUFFER_NUM_SAMPLES * 2];
	// In mono the voices get the second half, so that the mix can be spread to stereo over itself from the start
	std::span sound_voices{&sound_memory[voice_rendered_in_stereo ? 0 : SSI_TX_BUFFER_NUM_SAMPLES], output.size()};
	std::span sound_stereo{(StereoSample*)sound_memory, output.size()};
	memset(sound_voices.data(), 0, output.size() * sizeof(q31_t) * (voice_rendered_in_stereo ? 2 : 1));

	if (synth_mode::hasPairedSources(synthMode) && !voices_.empty()) [[unlikely]] {
		pairedSourceBlock =
		    synth_mode::usesPhysicalModels(synthMode) ? physicalBlock(*this) : virtualAnalogBlock(*this);
	}

	// Which saturation the voices run. The smooth one's ramp is updated even with no voices, so the next voice doesn't
	// ramp from a drive long gone
	voiceSaturation = VoiceSaturation::OFF;
	if (effectsOn.has(EffectStage::SATURATION)) {
		saturationRamp.update(unpatchedValues.get(params::UNPATCHED_SATURATION), kSoundUnit);
		voiceSaturation = VoiceSaturation::SMOOTH;
	}
	else if (!smoothDistortion() && clippingAmount != 0) {
		voiceSaturation = VoiceSaturation::LEGACY;
	}

	bool panVoicesTogether = false;
	int32_t panL = 0;
	int32_t panR = 0;
	if (!voices_.empty()) {

		// Very often, we'll just apply panning here at the Sound level rather than the Voice level
		bool applyingPanAtVoiceLevel =
		    (AudioEngine::renderInStereo
		     && ((lockedParams & VoiceNoteLocks::kPan)
		         || paramManager->getPatchCableSet()->doesParamHaveSomethingPatchedToIt(params::LOCAL_PAN)));

		// Setup filters
		bool thisHasFilters = hasFilters();
		bool lpfTurned = (patchedOn & LPF_ON) != 0;
		bool hpfTurned = (patchedOn & HPF_ON) != 0;
		if (paramLPF.p != PARAM_LPF_OFF) [[unlikely]] {
			// One of them may be on its way to its value
			lpfTurned = lpfIsOn(getSmoothedPatchedParamValue(params::LOCAL_LPF_FREQ, patchedValues),
			                    getSmoothedPatchedParamValue(params::LOCAL_LPF_MORPH, patchedValues));
			hpfTurned = hpfIsOn(getSmoothedPatchedParamValue(params::LOCAL_HPF_FREQ, patchedValues),
			                    getSmoothedPatchedParamValue(params::LOCAL_HPF_MORPH, patchedValues));
		}
		bool doLPF =
		    thisHasFilters
		    && (lpfMode == FilterMode::TRANSISTOR_24DB_DRIVE
		        || lpfMode == FilterMode::LPG // the voice's VCA, and its cell is lit by the envelope
		        || lpfTurned
		        || paramManager->getPatchCableSet()->doesParamHaveSomethingPatchedToIt(params::LOCAL_LPF_FREQ));
		bool doHPF =
		    thisHasFilters
		    && (hpfTurned
		        || paramManager->getPatchCableSet()->doesParamHaveSomethingPatchedToIt(params::LOCAL_HPF_FREQ));
		// A volume that's automated may be on at another time, so then the voices look for themselves. If it's been
		// noted then none of what it's from is automated
		if ((patchedOn & kNoted) != 0 || !anyAutomated(*paramManager->getPatchedParamSetSummary(), kSourceVolumes))
		    [[likely]] {
			volumesOn = kVolumesKnown | (patchedOn / VOLUMES_ON & kVolumeBits);
		}
		SharedPatching shared_patching;
		SharedPatching* shared = (voices_.size() > 1) ? &shared_patching : nullptr;
		for (auto it = voices_.begin(); it != voices_.end();) {
			ActiveVoice& voice = *it;

			bool voiceLPF = doLPF;
			bool voiceHPF = doHPF;
			if (lockedParams) [[unlikely]] {
				// A voice whose note locks a filter param runs that filter even if the knob value has it off
				// (the same params the Sound-level decision above looks at)
				voiceLPF = voiceLPF || (thisHasFilters && voice->noteLocks.hasAnyOf(VoiceNoteLocks::kLPF));
				voiceHPF = voiceHPF || (thisHasFilters && voice->noteLocks.hasAnyOf(VoiceNoteLocks::kHPF));
			}

			bool stillGoing = voice->render(modelStackWithSoundFlags, sound_voices.data(), sound_voices.size(),
			                                voice_rendered_in_stereo, applyingPanAtVoiceLevel, sourcesChanged, voiceLPF,
			                                voiceHPF, pitchAdjust, shared);
			if (!stillGoing) {
				this->checkVoiceExists(voice, "E201");
				this->freeActiveVoice(voice, modelStackWithSoundFlags, false);
			}
			++it;
		}
		volumesOn = 0;
		std::erase_if(voices_, [](const ActiveVoice& voice) { return voice->shouldBeDeleted(); });

		// Unless each voice panned itself, nothing's patched to pan, so can read it in this very basic way.
		panVoicesTogether = (patchedOn & PAN_ON) != 0 && !applyingPanAtVoiceLevel && AudioEngine::renderInStereo
		                    && shouldDoPanning(patchedValues.get(params::LOCAL_PAN) >> 1, &panL, &panR);
	}
	else {
		if (!delayWorkingState.doDelay) {
			reassessRenderSkippingStatus(modelStackWithSoundFlags);
		}
	}

	// KEOS's fast peak limiter — after the synth voices have summed, before the FX. The exciter and — above all —
	// summing a chord push this past full scale, and that hard clip is the harshness. Per channel: apply the gain,
	// pull it down fast when the output would pass the ceiling, and let it creep back up slowly. The gain is Q30
	// (1<<30 = unity) and the multiply goes through int64 so a near-unity gain can't overflow. The ceiling is the
	// Limiter knob (GLOBAL_KEOS_LIMITER, 0..2^30 unipolar): knob 0 bypasses the limiter entirely, above that it
	// sweeps -1..-25 dBFS. The range is deliberately deep: the engine's volume param caps its output near -18 dBFS
	// (headroom for the 8-voice sum), so a -0.5..-12 sweep sat above everything KEOS produces and the knob did
	// nothing — this range straddles the signal, chords included. The -6 dB default (knob 11) leaves headroom for
	// the FX. KEOS only — no other mode pays for it or changes.
	if (synth_mode::usesKeosModels(synthMode)) {
		// KEOS chorus — before the limiter, which then catches the chorus's peaks. The dry sum is written into a
		// short per-channel delay line and read back at a slowly modulated delay (10 ms base, ±0.5 ms, 0.45 Hz;
		// the channels' LFOs a quarter turn apart, which widens the image), then crossfaded with the dry at the
		// Chorus knob's wet fraction (GLOBAL_KEOS_CHORUS, 0..2^30 unipolar: knob 0 bypasses everything, above
		// that the wet rises to 0.30 — max -10.5 dB, and 0.7·dry + 0.3·wet never exceeds the dry's peak, so no
		// level bump). The LFO steps once per render block (0.45 Hz against a ~1 ms block — inaudible) and the
		// reads are nearest, so this costs about a dozen cycles per sample per track, and nothing at all at knob 0.
		// Mono renders have a zeroed R half: chorus of silence is silence. KEOS only — no other mode pays for it.
		int32_t chorusParam = paramFinalValues[params::GLOBAL_KEOS_CHORUS - params::FIRST_GLOBAL];
		if (chorusParam > 0) {
			if (keosChorusWasOff) { // first block since the knob left 0 (or since a skip): start from clean rings
				keosChorusBufL.fill(0);
				keosChorusBufR.fill(0);
				keosChorusWr = 0;
				keosChorusPhase = 0.0f;
				keosChorusWasOff = false;
			}
			int32_t wetQ30 = (int32_t)(((int64_t)chorusParam * 322122547) >> 30); // 0..2^30 → wet 0..0.30, Q30
			keosChorusPhase += (0.45f / 44100.0f) * (float)sound_stereo.size();   // the LFO, stepped once per block
			while (keosChorusPhase >= 1.0f)
				keosChorusPhase -= 1.0f;
			// the read positions: 441 samples (10 ms) ± 22 (0.5 ms), the channels a quarter turn apart
			int32_t posL = 441 + (int32_t)(22.0f * fm_sin_turns(keosChorusPhase));
			int32_t posR = 441 + (int32_t)(22.0f * fm_sin_turns(keosChorusPhase + 0.25f));
			for (StereoSample& s : sound_stereo) {
				keosChorusBufL[keosChorusWr] = s.l;
				keosChorusBufR[keosChorusWr] = s.r;
				int32_t wetL = keosChorusBufL[(keosChorusWr - posL) & 511];
				int32_t wetR = keosChorusBufR[(keosChorusWr - posR) & 511];
				// crossfade dry → wet, Q30 through int64 (the limiter's style)
				s.l += (int32_t)((((int64_t)wetL - s.l) * wetQ30) >> 30);
				s.r += (int32_t)((((int64_t)wetR - s.r) * wetQ30) >> 30);
				keosChorusWr = (keosChorusWr + 1) & 511;
			}
		}
		else if (!keosChorusWasOff) { // the on→off edge: zero the rings once so a stale tail can't leak into a later
			                          // use
			keosChorusBufL.fill(0);
			keosChorusBufR.fill(0);
			keosChorusWr = 0;
			keosChorusPhase = 0.0f;
			keosChorusWasOff = true;
		}

		int32_t limiterParam = paramFinalValues[params::GLOBAL_KEOS_LIMITER - params::FIRST_GLOBAL];
		if (limiterParam > 0) {
			// 0..2^30 → -1..-25 dBFS, linear in dB; one powf per block, not per sample
			float db = -(1.0f + (float)limiterParam * (24.0f / 1073741824.0f));
			int32_t ceiling = (int32_t)(2147483648.0f * powf(10.0f, db * 0.05f)); // 10^(db/20) of full scale
			for (StereoSample& s : sound_stereo) {
				int32_t yl = (int32_t)(((int64_t)s.l * keosLimiterGainL) >> 30);
				if ((yl < 0 ? -yl : yl) > ceiling) {
					keosLimiterGainL -= keosLimiterGainL >> 2; // fast attack: -25% per sample over the ceiling
				}
				else {
					keosLimiterGainL += (keosLimiterGainL >> 8) + 1; // slow release back toward unity
					if (keosLimiterGainL > (1 << 30))
						keosLimiterGainL = 1 << 30;
				}
				s.l = yl;

				int32_t yr = (int32_t)(((int64_t)s.r * keosLimiterGainR) >> 30);
				if ((yr < 0 ? -yr : yr) > ceiling) {
					keosLimiterGainR -= keosLimiterGainR >> 2;
				}
				else {
					keosLimiterGainR += (keosLimiterGainR >> 8) + 1;
					if (keosLimiterGainR > (1 << 30))
						keosLimiterGainR = 1 << 30;
				}
				s.r = yr;
			}
		}
		else {
			keosLimiterGainL = 1 << 30; // knob 0: the limiter is out of the path
			keosLimiterGainR = 1 << 30;
		}

		// KEOS stereo delay — after the limiter, the last word on the image: a Haas spread. One channel is delayed
		// by up to 5 ms (220 samples), which pulls the image toward the undelayed side — the time-based complement
		// to WIDTH's detune-based spread. The knob (GLOBAL_KEOS_DELAY, bipolar passthrough ±2^29): negative delays
		// L, positive R, 0 = bypass. One 512-entry ring holds the delayed channel's dry history; on the engage edge
		// the ring is zeroed and the channel crossfades dry→delayed over 220 samples (5 ms), so grabbing the knob
		// mid-note can't click — by the time the ramp ends the ring is refilled (delay ≤ 220). Steady state is
		// ~5-7 cycles per sample per track; knob centre costs nothing. Mono renders have a zeroed half: delaying
		// silence is silence. KEOS only — no other mode pays for it or changes.
		int32_t delayParam = paramFinalValues[params::GLOBAL_KEOS_DELAY - params::FIRST_GLOBAL];
		if (delayParam != 0) {
			if (keosDelayWasOff) { // first block since the knob left centre: clean ring, fade in from dry
				keosDelayBuf.fill(0);
				keosDelayWr = 0;
				keosDelayFade = 0;
				keosDelayWasOff = false;
			}
			const bool delayLeft = delayParam < 0;
			int32_t mag = delayParam < 0 ? -delayParam : delayParam;
			// the knob's edge (2^29) = 220 samples = 5.0 ms; cabled extremes clamp at the ring's depth
			int32_t delaySamples = (int32_t)(((int64_t)mag * 220) >> 29);
			if (delaySamples > 511)
				delaySamples = 511;
			for (StereoSample& s : sound_stereo) {
				int32_t& ch = delayLeft ? s.l : s.r;
				int32_t dry = ch;
				keosDelayBuf[keosDelayWr] = dry;
				int32_t delayed = keosDelayBuf[(keosDelayWr - delaySamples) & 511];
				int32_t out;
				if (keosDelayFade < (1 << 30)) { // the 5 ms engage ramp
					keosDelayFade += 4880190;    // 2^30 / 220
					if (keosDelayFade > (1 << 30))
						keosDelayFade = 1 << 30;
					out = dry + (int32_t)((((int64_t)delayed - dry) * keosDelayFade) >> 30);
				}
				else {
					out = delayed;
				}
				ch = out;
				keosDelayWr = (keosDelayWr + 1) & 511;
			}
		}
		else {
			keosDelayWasOff = true; // knob back at centre: the ring goes stale, zeroed at the next engage
		}
	}

	int32_t postFXVolume = paramFinalValues[params::GLOBAL_VOLUME_POST_FX - params::FIRST_GLOBAL];
	int32_t postReverbVolume = paramFinalValues[params::GLOBAL_VOLUME_POST_REVERB_SEND - params::FIRST_GLOBAL];

	if (postReverbVolumeLastTime == -1) {
		postReverbVolumeLastTime = postReverbVolume;
	}

	// Which of the effects that are on can do one channel for both. (Not before the voices have rendered: starting to
	// skip rendering, just above, can end the mod FX's tail)
	int32_t modFXDepth = 0;
	int32_t modFXRate = 0;
	int32_t bass = 0;
	int32_t treble = 0;
	EffectStages monoCapable;
	if (effectsOn.has(EffectStage::DISTORTION)) {
		monoCapable.set(EffectStage::DISTORTION,
		                decimationIsMono(unpatchedValues.get(params::UNPATCHED_SAMPLE_RATE_REDUCTION)));
	}
	if (effectsOn.has(EffectStage::MOD_FX)) {
		modFXDepth = paramFinalValues[params::GLOBAL_MOD_FX_DEPTH - params::FIRST_GLOBAL];
		modFXRate = paramFinalValues[params::GLOBAL_MOD_FX_RATE - params::FIRST_GLOBAL];
		monoCapable.set(EffectStage::MOD_FX, modFXType_ == ModFXType::PHASER && modfx.phaserMemoryIsMono());
	}
	if (effectsOn.has(EffectStage::EQ)) {
		bass = unpatchedValues.get(params::UNPATCHED_BASS);
		treble = unpatchedValues.get(params::UNPATCHED_TREBLE);
		monoCapable.set(EffectStage::EQ, eqIsMono(bass, treble));
	}
	const EffectsPlan plan = planEffects(effectsOn.ofMix(), monoCapable, voice_rendered_in_stereo, panVoicesTogether);

	// Then do them
	bool inStereo = voice_rendered_in_stereo;
	if (plan.panFirst) {
		deluge::dsp::panToStereo(sound_voices.data(), inStereo, sound_stereo, panL, panR);
		inStereo = true;
	}
	auto ensureStereo = [&] {
		if (!inStereo) {
			deluge::dsp::spreadToStereo(sound_voices.data(), sound_stereo);
			inStereo = true;
		}
	};

	if (plan.inMono.has(EffectStage::DISTORTION)) {
		processSRRAndBitcrushing(sound_voices, &postFXVolume, paramManager, kSoundUnit);
	}
	else if (plan.on.has(EffectStage::DISTORTION)) {
		ensureStereo();
		processSRRAndBitcrushing(sound_stereo, &postFXVolume, paramManager, kSoundUnit);
	}
	if (plan.inMono.has(EffectStage::MOD_FX)) {
		modfx.processPhaserInMono(sound_voices, modFXRate, modFXDepth, &postFXVolume, paramManager, !voices_.empty());
	}
	else if (plan.on.has(EffectStage::MOD_FX)) {
		ensureStereo();
		processModFX(sound_stereo, modFXType_, modFXRate, modFXDepth, &postFXVolume, paramManager, !voices_.empty(),
		             reverbSendAmount >> 1);
	}
	if (plan.inMono.has(EffectStage::EQ)) {
		processEQ(sound_voices, paramManager, bass, treble);
	}
	else if (plan.on.has(EffectStage::EQ)) {
		ensureStereo();
		processEQ(sound_stereo, paramManager, bass, treble);
	}
	if (plan.on.has(EffectStage::DELAY)) {
		ensureStereo();
		delay.process(sound_stereo, delayWorkingState);
	}
	if (plan.on.has(EffectStage::STUTTER)) {
		ensureStereo();
		processStutter(sound_stereo, paramManager);
	}
	if (plan.on.has(EffectStage::WIDTH)) {
		deluge::dsp::renderStereoWidth(sound_stereo, stereoWidth);
	}

	// The rest goes in one pass, straight into the output unless there's something still to do to this sound alone
	const bool compress = effectsOn.has(EffectStage::COMPRESSOR);
	const bool record = recorder != nullptr && recorder->status < RecorderStatus::FINISHED_CAPTURING_BUT_STILL_WRITING;
	const bool straightToOutput = !compress && !record;

	// The volume moves by an increment so that we can respond better to sidechain volume ducking, which is done
	// through post-FX volume.
	const int32_t postReverbVolumeIncrement =
	    postReverbVolume == postReverbVolumeLastTime
	        ? 0
	        : deluge::divideBySmall(postReverbVolume - postReverbVolumeLastTime, (int32_t)output.size());
	const deluge::dsp::OutputLevels levels{
	    .volume = multiply_32x32_rshift32(postReverbVolume, postFXVolume) << 5,
	    .volumeIncrement = multiply_32x32_rshift32(postFXVolume, postReverbVolumeIncrement) << 5,
	    .reverbSend = reverbSendAmount != 0 ? multiply_32x32_rshift32(postFXVolume, reverbSendAmount) << 5 : 0,
	    .pan = panVoicesTogether && !plan.panFirst,
	    .panL = panL,
	    .panR = panR,
	};
	deluge::dsp::mixSound(inStereo ? sound_memory : sound_voices.data(), inStereo,
	                      straightToOutput ? output : sound_stereo, straightToOutput, reverbBuffer, levels);
	if (reverbSendAmount != 0) {
		// We've generated some sound. If reverb is happening, make note
		AudioEngine::timeThereWasLastSomeReverb = AudioEngine::audioSampleTimer;
	}

	if (compress) {
		const q31_t threshold = unpatchedValues.get(params::UNPATCHED_COMPRESSOR_THRESHOLD);
		if (compressor.getThreshold() != threshold) {
			compressor.setThreshold(threshold);
		}
		compressor.renderVolNeutral(sound_stereo, postFXVolume);
	}

	if (record) {
		// we need to double it because for reasons I don't understand audio clips max volume is half the sample volume
		recorder->feedAudio(sound_stereo, true, 2);
	}

	if (!straightToOutput) {
		// add the sound to the output, i.e. output = output + sound
		std::ranges::transform(output, sound_stereo, output.begin(), std::plus{});
	}

	postReverbVolumeLastTime = postReverbVolume;

	sourcesChanged = 0;
	expressionSourcesChangedAtSynthLevel.reset();
	for (int i = 0; i < kNumSources; i++) {
		sources[i].dxPatchChanged = false;
	}

	// Unlike all the other possible reasons we might want to start skipping rendering, delay.repeatsUntilAbandon may
	// have changed state just now.
	if (!voices_.empty()) {
		startSkippingRenderingAtTime = 0; // There's no skipping with voices
	}
	else if (!delay.repeatsUntilAbandon || startSkippingRenderingAtTime) {
		reassessRenderSkippingStatus(modelStackWithSoundFlags);
	}

	doParamLPF(output.size(), modelStackWithSoundFlags);
}

// This is virtual, and gets extended by drums!
void Sound::setSkippingRendering(bool newSkipping) {
	skippingRendering = newSkipping;
}

// Unusually, modelStack may be supplied as NULL, because when unassigning all voices e.g. on song swap, we won't have
// it.
void Sound::startSkippingRendering(ModelStackWithSoundFlags* modelStack) {
	timeStartedSkippingRenderingModFX = AudioEngine::audioSampleTimer;
	timeStartedSkippingRenderingLFO = AudioEngine::audioSampleTimer;
	timeStartedSkippingRenderingArp = AudioEngine::audioSampleTimer;
	// compressor.status = EnvelopeStage::OFF; // Was this doing anything? Have removed, to make all of this completely
	// reversible without doing anything

	setSkippingRendering(true);
	if (grainFX) { // grainFX is null unless GRAIN mod-FX has been used — guard like every other access
		grainFX->startSkippingRendering();
	}
	stopParamLPF(modelStack);
}

void Sound::stopSkippingRendering(ArpeggiatorSettings* arpSettings) {
	if (skippingRendering) {

		int32_t modFXTimeOff = AudioEngine::audioSampleTimer
		                       - timeStartedSkippingRenderingModFX; // This variable is a good indicator of whether it
		                                                            // actually was skipping at all

		// If rendering was actually stopped for any length of time...
		if (modFXTimeOff) {

			// Do LFO
			globalLFO1.tick(AudioEngine::audioSampleTimer - timeStartedSkippingRenderingLFO,
			                getGlobalLFOPhaseIncrement(LFO1_ID, params::GLOBAL_LFO_FREQ_1));
			globalLFO3.tick(AudioEngine::audioSampleTimer - timeStartedSkippingRenderingLFO,
			                getGlobalLFOPhaseIncrement(LFO3_ID, params::GLOBAL_LFO_FREQ_2));

			// Do Mod FX
			modfx.tickLFO(modFXTimeOff, paramFinalValues[params::GLOBAL_MOD_FX_RATE - params::FIRST_GLOBAL]);

			// Do arp
			getArpBackInTimeAfterSkippingRendering(arpSettings);

			// Do sidechain
			// if (paramManager->getPatchCableSet()->isSourcePatchedToSomething(PatchSource::SIDECHAIN)) {
			if (AudioEngine::sizeLastSideChainHit) {
				sidechain.registerHitRetrospectively(AudioEngine::sizeLastSideChainHit,
				                                     AudioEngine::audioSampleTimer - AudioEngine::timeLastSideChainHit);
				//}
			}
			// Special state to make it grab the actual value the first time it's rendered
			postReverbVolumeLastTime = -1;

			// clearModFXMemory(); // No need anymore, now we wait for this to basically empty before starting skipping
		}

		setSkippingRendering(false);
	}
}

void Sound::getArpBackInTimeAfterSkippingRendering(ArpeggiatorSettings* arpSettings) {

	if (skippingRendering) {
		if (arpSettings != nullptr && arpSettings->mode != ArpMode::OFF) {
			uint32_t phaseIncrement =
			    arpSettings->getPhaseIncrement(paramFinalValues[params::GLOBAL_ARP_RATE - params::FIRST_GLOBAL]);
			getArp()->gatePos +=
			    (phaseIncrement >> 8) * (AudioEngine::audioSampleTimer - timeStartedSkippingRenderingArp);

			timeStartedSkippingRenderingArp = AudioEngine::audioSampleTimer;
		}
	}
}

uint32_t Sound::getGlobalLFOPhaseIncrement(LFO_ID lfoId, deluge::modulation::params::Global param) {
	LFOConfig& config = lfoConfig[lfoId];
	if (config.syncLevel == SYNC_LEVEL_NONE) {
		return paramFinalValues[param - params::FIRST_GLOBAL];
	}
	return getSyncedLFOPhaseIncrement(config);
}

uint32_t Sound::getSyncedLFOPhaseIncrement(const LFOConfig& config) {
	return syncedLFOPhaseIncrement(config, playbackHandler.getTimePerInternalTickInverse());
}

uint32_t Sound::syncedLFOPhaseIncrement(const LFOConfig& config, uint32_t tickInverse) {
	uint32_t phaseIncrement = tickInverse >> (SYNC_LEVEL_256TH - config.syncLevel);
	switch (config.syncType) {
	case SYNC_TYPE_EVEN:
		// Nothing to do
		break;
	case SYNC_TYPE_TRIPLET:
		phaseIncrement = phaseIncrement * 3 / 2;
		break;
	case SYNC_TYPE_DOTTED:
		phaseIncrement = phaseIncrement * 2 / 3;
		break;
	}
	return phaseIncrement;
}

void Sound::resyncGlobalLFOs(bool reset_state) {
	if (!playbackHandler.isEitherClockActive()) {
		return; // no clock, no sync
	}
	// TOOD: convert to a guard clause. Now avoiding re-indenting the whole function.
	if (lfoConfig[LFO1_ID].syncLevel != SYNC_LEVEL_NONE) {

		timeStartedSkippingRenderingLFO =
		    AudioEngine::audioSampleTimer; // Resets the thing where the number of samples skipped is later converted
		                                   // into LFO phase increment

		globalLFO1.setGlobalInitialPhase(lfoConfig[LFO1_ID], reset_state);

		uint32_t timeSinceLastTick;

		int64_t lastInternalTickDone = playbackHandler.getCurrentInternalTickCount(&timeSinceLastTick);

		// If we're right at the first tick, no need to do anything else!
		if (lastInternalTickDone || timeSinceLastTick) {
			uint32_t numInternalTicksPerPeriod = 3 << (SYNC_LEVEL_256TH - lfoConfig[LFO1_ID].syncLevel);
			switch (lfoConfig[LFO1_ID].syncType) {
			case SYNC_TYPE_EVEN:
				// Nothing to do
				break;
			case SYNC_TYPE_TRIPLET:
				numInternalTicksPerPeriod = numInternalTicksPerPeriod * 2 / 3;
				break;
			case SYNC_TYPE_DOTTED:
				numInternalTicksPerPeriod = numInternalTicksPerPeriod * 3 / 2;
				break;
			}
			uint32_t offsetTicks = (uint64_t)lastInternalTickDone % (uint16_t)numInternalTicksPerPeriod;

			// If we're right at a bar (or something), no need to do anyting else
			if (timeSinceLastTick || offsetTicks) {
				uint32_t timePerInternalTick = playbackHandler.getTimePerInternalTick();
				uint32_t timePerPeriod = numInternalTicksPerPeriod * timePerInternalTick;
				uint32_t offsetTime = offsetTicks * timePerInternalTick + timeSinceLastTick;
				globalLFO1.phase += (uint32_t)((float)offsetTime / timePerPeriod * 4294967296);
			}
		}
	}
	if (lfoConfig[LFO3_ID].syncLevel != SYNC_LEVEL_NONE) {

		timeStartedSkippingRenderingLFO =
		    AudioEngine::audioSampleTimer; // Resets the thing where the number of samples skipped is later converted
		                                   // into LFO phase increment

		globalLFO3.setGlobalInitialPhase(lfoConfig[LFO3_ID], reset_state);

		uint32_t timeSinceLastTick;

		int64_t lastInternalTickDone = playbackHandler.getCurrentInternalTickCount(&timeSinceLastTick);

		// If we're right at the first tick, no need to do anything else!
		if (lastInternalTickDone || timeSinceLastTick) {
			uint32_t numInternalTicksPerPeriod = 3 << (SYNC_LEVEL_256TH - lfoConfig[LFO3_ID].syncLevel);
			switch (lfoConfig[LFO3_ID].syncType) {
			case SYNC_TYPE_EVEN:
				// Nothing to do
				break;
			case SYNC_TYPE_TRIPLET:
				numInternalTicksPerPeriod = numInternalTicksPerPeriod * 2 / 3;
				break;
			case SYNC_TYPE_DOTTED:
				numInternalTicksPerPeriod = numInternalTicksPerPeriod * 3 / 2;
				break;
			}
			uint32_t offsetTicks = (uint64_t)lastInternalTickDone % (uint16_t)numInternalTicksPerPeriod;

			// If we're right at a bar (or something), no need to do anyting else
			if (timeSinceLastTick || offsetTicks) {
				uint32_t timePerInternalTick = playbackHandler.getTimePerInternalTick();
				uint32_t timePerPeriod = numInternalTicksPerPeriod * timePerInternalTick;
				uint32_t offsetTime = offsetTicks * timePerInternalTick + timeSinceLastTick;
				globalLFO3.phase += (uint32_t)((float)offsetTime / timePerPeriod * 4294967296);
			}
		}
	}
}

// ------------------------------------
// ModControllable implementation
// ------------------------------------

// whichKnob is either which physical mod knob, or which MIDI CC code.
// For mod knobs, supply midiChannel as 255
// Returns false if fail due to insufficient RAM.
bool Sound::learnKnob(MIDICable* cable, ParamDescriptor paramDescriptor, uint8_t whichKnob, uint8_t modKnobMode,
                      uint8_t midiChannel, Song* song) {

	// If a mod knob
	if (midiChannel >= 16) {

		// If that knob was patched to something else...
		bool overwroteExistingKnob = (modKnobs[modKnobMode][whichKnob].paramDescriptor != paramDescriptor);

		modKnobs[modKnobMode][whichKnob].paramDescriptor = paramDescriptor;

		if (overwroteExistingKnob) {
			ensureInaccessibleParamPresetValuesWithoutKnobsAreZero(song);
		}

		return true;
	}

	// If a MIDI knob
	else {
		return ModControllableAudio::learnKnob(cable, paramDescriptor, whichKnob, modKnobMode, midiChannel, song);
	}
}

// Song may be NULL
void Sound::ensureInaccessibleParamPresetValuesWithoutKnobsAreZero(Song* song) {

	// We gotta do this for any backedUpParamManagers too!
	int32_t i = song->backedUpParamManagers.search((uint32_t)(ModControllableAudio*)this,
	                                               GREATER_OR_EQUAL); // Search by first word only.

	while (true) {
		if (i >= song->backedUpParamManagers.getNumElements()) {
			break;
		}
		BackedUpParamManager* backedUp = (BackedUpParamManager*)song->backedUpParamManagers.getElementAddress(i);
		if (backedUp->modControllable != this) {
			break;
		}

		if (backedUp->clip) {
			char modelStackMemory[MODEL_STACK_MAX_SIZE];
			ModelStackWithThreeMainThings* modelStackWithThreeMainThings =
			    setupModelStackWithThreeMainThingsButNoNoteRow(modelStackMemory, song, this, backedUp->clip,
			                                                   &backedUp->paramManager);
			ensureInaccessibleParamPresetValuesWithoutKnobsAreZero(modelStackWithThreeMainThings);
		}
		else {
			ensureInaccessibleParamPresetValuesWithoutKnobsAreZeroWithMinimalDetails(&backedUp->paramManager);
		}
		i++;
	}

	song->ensureInaccessibleParamPresetValuesWithoutKnobsAreZero(this); // What does this do exactly, again?
}

const uint8_t patchedParamsWhichShouldBeZeroIfNoKnobAssigned[] = {
    params::LOCAL_PITCH_ADJUST, params::LOCAL_OSC_A_PITCH_ADJUST, params::LOCAL_OSC_B_PITCH_ADJUST,
    params::LOCAL_MODULATOR_0_PITCH_ADJUST, params::LOCAL_MODULATOR_1_PITCH_ADJUST};

void Sound::ensureInaccessibleParamPresetValuesWithoutKnobsAreZeroWithMinimalDetails(ParamManager* paramManager) {

	for (int32_t i = 0; i < sizeof(patchedParamsWhichShouldBeZeroIfNoKnobAssigned); i++) {
		int32_t p = patchedParamsWhichShouldBeZeroIfNoKnobAssigned[i];
		ensureParamPresetValueWithoutKnobIsZeroWithMinimalDetails(paramManager, p);
	}
}

// Song may be NULL
void Sound::ensureInaccessibleParamPresetValuesWithoutKnobsAreZero(ModelStackWithThreeMainThings* modelStack) {

	ModelStackWithParamCollection* modelStackWithParamCollection =
	    modelStack->paramManager->getPatchCableSet(modelStack);

	for (int32_t i = 0; i < sizeof(patchedParamsWhichShouldBeZeroIfNoKnobAssigned); i++) {
		ModelStackWithParamId* modelStackWithParamId =
		    modelStackWithParamCollection->addParamId(patchedParamsWhichShouldBeZeroIfNoKnobAssigned[i]);
		ModelStackWithAutoParam* modelStackWithAutoParam = modelStackWithParamId->paramCollection->getAutoParamFromId(
		    modelStackWithParamId, false); // Don't allow creation
		if (modelStackWithAutoParam->autoParam) {
			ensureParamPresetValueWithoutKnobIsZero(modelStackWithAutoParam);
		}
	}
}

// Only worked for patched params
void Sound::ensureParamPresetValueWithoutKnobIsZero(ModelStackWithAutoParam* modelStack) {

	// If the param is automated, we'd better not try setting it to 0 - the user probably wants the automation
	if (modelStack->autoParam->isAutomated()) {
		return;
	}

	for (int32_t k = 0; k < kNumModButtons; k++) {
		for (int32_t w = 0; w < kNumPhysicalModKnobs; w++) {
			if (modKnobs[k][w].paramDescriptor.isSetToParamWithNoSource(modelStack->paramId)) {
				return;
			}
		}
	}

	bool any_assigned = std::ranges::any_of(midi_knobs, [&](const MIDIKnob& knob) {
		return knob.paramDescriptor.isSetToParamWithNoSource(modelStack->paramId);
	});

	// No knobs were assigned to this param, so make it 0
	if (!any_assigned) {
		modelStack->autoParam->setCurrentValueWithNoReversionOrRecording(modelStack, 0);
	}
}

void Sound::ensureParamPresetValueWithoutKnobIsZeroWithMinimalDetails(ParamManager* paramManager, int32_t p) {

	AutoParam* param = &paramManager->getPatchedParamSet()->params[p];

	// If the param is automated, we'd better not try setting it to 0 - the user probably wants the automation
	if (param->isAutomated()) {
		return;
	}

	for (int32_t k = 0; k < kNumModButtons; k++) {
		for (int32_t w = 0; w < kNumPhysicalModKnobs; w++) {
			if (modKnobs[k][w].paramDescriptor.isSetToParamWithNoSource(p)) {
				return;
			}
		}
	}

	bool any_assigned = std::ranges::any_of(midi_knobs, [&](const MIDIKnob& knob) {
		return knob.paramDescriptor.isSetToParamWithNoSource(p); //<
	});

	// No knobs were assigned to this param, so make it 0
	if (!any_assigned) {
		param->setCurrentValueBasicForSetup(0);
	}
}

void Sound::doneReadingFromFile() {
	if (synth_mode::usesPhysicalModels(synthMode)) {
		numUnison = 1; // as setSynthMode() leaves it
	}
	calculateEffectiveVolume();
	recalculateFineTuner();

	for (int32_t s = 0; s < kNumSources; s++) {
		sources[s].doneReadingFromFile(this);
	}

	setupUnisonDetuners(nullptr);
	setupUnisonStereoSpread();

	for (int32_t m = 0; m < kNumModulators; m++) {
		recalculateModulatorTransposer(m, nullptr);
	}
}

// Set cents for master transpose
void Sound::set_cents(int8_t new_cents) {
	cents = new_cents;
	recalculateFineTuner();
}

// Setup master transpose
void Sound::recalculateFineTuner() {
	fineTuner.setup((int32_t)cents * 42949672);
}

// Unusually, modelStack may be supplied as NULL, because when unassigning all voices e.g. on song swap, we won't have
// it.
void Sound::voiceUnassigned(ModelStackWithSoundFlags* modelStack) {
	reassessRenderSkippingStatus(modelStack);
}

// modelStack may be NULL if no voices currently active
void Sound::setupUnisonDetuners(ModelStackWithSoundFlags* modelStack) {
	if (numUnison != 1) {
		int32_t detuneScaled = (int32_t)unisonDetune * 42949672;
		int32_t lowestVoice = -(detuneScaled >> 1);
		int32_t voiceSpacing = detuneScaled / (numUnison - 1);

		for (int32_t u = 0; u < numUnison; u++) {

			// Middle unison part gets no detune
			if ((numUnison & 1) && u == ((numUnison - 1) >> 1)) {
				unisonDetuners[u].setNoDetune();
			}
			else {
				unisonDetuners[u].setup(lowestVoice + voiceSpacing * u);
			}
		}
	}
	recalculateAllVoicePhaseIncrements(modelStack); // Can handle NULL
}

void Sound::setupUnisonStereoSpread() {
	if (numUnison != 1) {
		int32_t spreadScaled = (int32_t)unisonStereoSpread * 42949672;
		int32_t lowestVoice = -(spreadScaled >> 1);
		int32_t voiceSpacing = spreadScaled / (numUnison - 1);

		for (int32_t u = 0; u < numUnison; u++) {
			// alternate the voices like -2 +1 0 -1 +2 for more balanced
			// interaction with detune
			bool isOdd = std::min(u, numUnison - 1 - u) & 1;
			int32_t sign = isOdd ? -1 : 1;

			unisonPan[u] = sign * (lowestVoice + voiceSpacing * u);
			shouldDoPanning(unisonPan[u], &unisonAmplitudeL[u], &unisonAmplitudeR[u]);
		}
	}
}

void Sound::calculateEffectiveVolume() {
	// volumeNeutralValueForUnison = (float)getParamNeutralValue(params::LOCAL_VOLUME) / sqrt(numUnison);
	volumeNeutralValueForUnison = (float)134217728 / sqrtf(numUnison);
}

// With Track Link, the routes a template adds where the edited clip lacks them are linked edits, which create them in
// every clip sharing the sound (see deluge::soundTemplateFits()).
PLACE_SDRAM_TEXT Error Sound::templateFits(deluge::SoundTemplate soundTemplate,
                                           ModelStackWithThreeMainThings const* modelStack,
                                           PatchingReservation& reservation) const {
	return deluge::soundTemplateFits(soundTemplate, synthMode, modelStack, reservation);
}

// One case per template, each a list of the values it sets.
// NOLINTNEXTLINE(readability-function-cognitive-complexity)
bool Sound::applyTemplate(deluge::SoundTemplate soundTemplate, ModelStackWithThreeMainThings* modelStack) {
	using deluge::SoundTemplate;
	using deluge::modulation::EnvelopeFollow;
	using deluge::modulation::EnvelopeMode;

	// Deleting and adding cables rebuilds the patching. Memory for that, and with Track Link room in every clip for
	// the routes added, first, so the template applies whole or not at all.
	PatchingReservation reservation;
	Error error = templateFits(soundTemplate, modelStack, reservation);
	if (error != Error::NONE) {
		display->displayError(error);
		return false;
	}

	// Changing modes, oscillators and cables under sounding notes isn't worth the edge cases - Synth Mode does the same
	killAllVoices();

	// Fresh configs, so the curves go back to the classic shape too
	auto setModes = [&](EnvelopeMode mode, EnvelopeFollow env2Follow = EnvelopeFollow::Z) {
		envelopeConfig[0] = {.mode = mode};
		envelopeConfig[1] = {.mode = mode, .follow = env2Follow};
	};

	// Through the parameter's control, so it edits the same layer as turning the knob would: the clip value,
	// the linked baseline with Track Link on, or automation while recording
	auto setRawParam = [&](int32_t p, int32_t value) {
		ModelStackWithAutoParam* modelStackWithParam = modelStack->getPatchedAutoParamFromId(p);
		if (modelStackWithParam->autoParam != nullptr) {
			modelStackWithParam->paramCollection->setValueFromControl(value, modelStackWithParam);
		}
	};
	auto setParam = [&](int32_t p, int32_t userValue) { setRawParam(p, getParamFromUserValue(p, userValue)); };

	PatchCableSet* patchCableSet = modelStack->paramManager->getPatchCableSet();
	// The model stacks for params and cables share modelStack's memory, so build this one afresh for each use
	auto cablesModelStack = [&] {
		return modelStack->addParamCollectionSummary(modelStack->paramManager->getPatchCableSetSummary());
	};

	auto addCable = [&](PatchSource s, int32_t p, int32_t userAmount) {
		addCableIfMissing(modelStack, s, p, userAmount);
	};
	auto addExpressionCables = [&] {
		for (auto [source, p, userAmount] : deluge::defaultExpressionCables(synthMode)) {
			addCable(source, p, userAmount);
		}
	};
	// Deleting re-sorts the cables, so start again after each one
	auto deleteCablesIf = [&](auto shouldDelete) {
		for (int32_t c = 0; c < patchCableSet->numPatchCables;) {
			if (shouldDelete(patchCableSet->patchCables[c])) {
				// Reserved above, so this can't fail; if it did, the cable would stay and retrying would loop.
				if (!patchCableSet->deletePatchCable(cablesModelStack(), c)) {
					return;
				}
				c = 0;
			}
			else {
				c++;
			}
		}
	};

	switch (soundTemplate) {
	case SoundTemplate::ADSR:
		// The envelopes and expression cables a new synth has
		setModes(EnvelopeMode::ADSR);
		for (auto [p, value] : kDefaultSynthEnvelopes) {
			setRawParam(p, value);
		}
		addExpressionCables();
		break;

	case SoundTemplate::DRUM:
		setModes(EnvelopeMode::AHD);
		// In AHD, the decay param sets the hold and the release param the decay. Sustain is unused
		setParam(params::LOCAL_ENV_0_ATTACK, 0);
		setParam(params::LOCAL_ENV_0_DECAY, kDrumTemplateEnv1Hold);
		setParam(params::LOCAL_ENV_0_RELEASE, kDrumTemplateEnv1Decay);
		setParam(params::LOCAL_ENV_1_ATTACK, 0);
		setParam(params::LOCAL_ENV_1_DECAY, 0);
		setParam(params::LOCAL_ENV_1_RELEASE, kDrumTemplateEnv2Decay);
		addExpressionCables();
		break;

	case SoundTemplate::MPE:
		setModes(EnvelopeMode::MPE, EnvelopeFollow::Y);
		// In MPE mode attack and release are how fast the envelope follows its input, and sustain is its level with
		// no input. Envelope 1 is silent without pressure; envelope 2 sits half way so centred Y leaves it there.
		// Decay is unused
		setParam(params::LOCAL_ENV_0_ATTACK, kMpeTemplateSlewUp);
		setParam(params::LOCAL_ENV_0_SUSTAIN, 0);
		setParam(params::LOCAL_ENV_0_RELEASE, kMpeTemplateSlewDown);
		setParam(params::LOCAL_ENV_1_ATTACK, kMpeTemplateSlewUp);
		setParam(params::LOCAL_ENV_1_SUSTAIN, kMpeTemplateEnv2Level);
		setParam(params::LOCAL_ENV_1_RELEASE, kMpeTemplateSlewDown);

		// The envelopes now carry the expression, so drop cables that would apply it a second time: pressure to
		// volume (envelope 1 is the volume envelope), and Y to anything envelope 2 is already patched to. Cables
		// adjusting those cables' depth go with them
		deleteCablesIf([&](const PatchCable& cable) { return deluge::mpeTemplateDropsCable(cable, *patchCableSet); });
		break;

	case SoundTemplate::DX7:
		// What a new DX7 synth gets (see setupAsBlankSynth): the DX7 engine on oscillator 1 makes the sound, and
		// takes velocity itself, so the only cables are the expression ones
		if (synthMode != SynthMode::SUBTRACTIVE) {
			setSynthMode(SynthMode::SUBTRACTIVE, modelStack->song);
		}
		setModes(EnvelopeMode::ADSR);
		lpfMode = FilterMode::TRANSISTOR_24DB;
		hpfMode = FilterMode::HPLADDER;
		sources[0].setOscType(OscType::DX7); // also makes its patch, if it has none yet
		for (auto [p, value] : dxSynthParams()) {
			setRawParam(p, value);
		}
		deleteCablesIf([](const PatchCable&) { return true; });
		addExpressionCables();

		// The filter mode decides which cables are allowed
		setupPatchingForAllParamManagers(modelStack->song);
		break;

	case SoundTemplate::SAMPLE: {
		// What a new kit row gets (see setupAsSample), applied to a sound that already exists. FX, arp and the like
		// are left alone
		if (synthMode != SynthMode::SUBTRACTIVE) {
			setSynthMode(SynthMode::SUBTRACTIVE, modelStack->song);
		}
		setupSampleRowModes();
		for (Source& source : sources) {
			source.setOscType(OscType::SAMPLE);
			source.transpose = 0;
			source.setCents(0);
		}
		transpose = 0;
		set_cents(0);
		ModelStackWithSoundFlags* modelStackWithSoundFlags = modelStack->addSoundFlags();
		setNumUnison(1, modelStackWithSoundFlags);
		setUnisonDetune(kDefaultUnisonDetune, modelStackWithSoundFlags);

		for (auto [p, value] : sampleRowParams()) {
			setRawParam(p, value);
		}

		// Only the cable a new kit row has
		deleteCablesIf([](const PatchCable&) { return true; });
		addCable(PatchSource::VELOCITY, params::LOCAL_VOLUME, kSampleDrumVelocityCableUserValue);

		// The filter mode decides which cables are allowed
		setupPatchingForAllParamManagers(modelStack->song);
		break;
	}
	}
	return true;
}

bool Sound::addCableIfMissing(ModelStackWithThreeMainThings* modelStack, PatchSource source, int32_t p,
                              int32_t userAmount, std::optional<Polarity> polarity) {
	PatchCableSet* patchCableSet = modelStack->paramManager->getPatchCableSet();
	ParamDescriptor destination;
	destination.setToHaveParamOnly(p);
	if (patchCableSet->getPatchCableIndex(source, destination) != 255) {
		return true;
	}
	ParamDescriptor cable;
	cable.setToHaveParamAndSource(p, source);
	int32_t amount = getParamFromUserValue(params::PATCH_CABLE, static_cast<int8_t>(userAmount));
	// The amounts are in the old maths: convert them if the new cable comes out unipolar, as a new cable takes its
	// source's default polarity
	if (!polarity && PatchCable::getDefaultPolarity(source) == Polarity::UNIPOLAR && source != PatchSource::X
	    && source != PatchSource::Y) {
		amount = PatchCableSet::convertLegacyUnipolarAmount(p, amount,
		                                                    modelStack->paramManager->getPatchedValueForRender(p));
	}
	// Through the cable's control, so it edits the same layer as turning the knob would
	ModelStackWithParamId* model_stack_with_id =
	    modelStack->addParamCollectionSummary(modelStack->paramManager->getPatchCableSetSummary())
	        ->addParamId(static_cast<int32_t>(cable.data));
	if (Output::linkedEditCreatesRoute(model_stack_with_id, false)) {
		// The routes it makes in every clip take the polarity asked for
		std::optional<Output::CreatedRoutePolarity> chosen;
		if (polarity) {
			chosen.emplace(*polarity);
		}
		patchCableSet->setValueFromControl(amount, model_stack_with_id);
		return true;
	}
	ModelStackWithAutoParam* model_stack_with_param = patchCableSet->getAutoParamFromId(model_stack_with_id, true);
	if (model_stack_with_param->autoParam == nullptr) {
		return false;
	}
	if (polarity && PatchCable::hasPolarity(source)) {
		const uint8_t c = patchCableSet->getPatchCableIndex(source, destination);
		if (c != 255) {
			patchCableSet->patchCables[c].polarity = *polarity;
		}
	}
	patchCableSet->setValueFromControl(amount, model_stack_with_param);
	return true;
}

Error Sound::setupPhysicalPatching(ModelStackWithThreeMainThings* modelStack) {
	// Position off: struck at the end, the plainest sound, and the cheapest (no comb). It's the virtual analog mode's
	// shape and FM's carrier feedback too, which a sound switched in from there would otherwise bring along. Each
	// resonator undamped, its modulator's pulse width at its menu's bottom, so a note rings as long as it can, and at
	// full level (1), its modulator's level at 50 in its menu. Each through its control, as the menu sets it: with
	// Track Link in every clip sharing the sound
	struct ParamSetting {
		int32_t p;
		int32_t value;
	};
	const std::array<ParamSetting, 6> settings{{
	    {params::LOCAL_CARRIER_0_FEEDBACK, std::numeric_limits<int32_t>::min()},
	    {params::LOCAL_CARRIER_1_FEEDBACK, std::numeric_limits<int32_t>::min()},
	    {params::LOCAL_MODULATOR_0_PHASE_WIDTH, std::numeric_limits<int32_t>::min()},
	    {params::LOCAL_MODULATOR_1_PHASE_WIDTH, std::numeric_limits<int32_t>::min()},
	    {params::LOCAL_MODULATOR_0_VOLUME, std::numeric_limits<int32_t>::max()},
	    {params::LOCAL_MODULATOR_1_VOLUME, std::numeric_limits<int32_t>::max()},
	}};
	for (const auto [p, value] : settings) {
		ModelStackWithAutoParam* modelStackWithParam = modelStack->getPatchedAutoParamFromId(p);
		if (modelStackWithParam->autoParam != nullptr) {
			modelStackWithParam->paramCollection->setValueFromControl(value, modelStackWithParam);
		}
	}

	// Velocity to how hard each exciter strikes, and to how bright, for those that have a brightness (a strike has
	// none: its hardness is its brightness)
	struct VelocityCable {
		int32_t p;
		bool wanted;
	};
	const std::array<VelocityCable, 4> cables{{
	    {params::LOCAL_OSC_A_PHASE_WIDTH, true},
	    {params::LOCAL_OSC_B_PHASE_WIDTH, true},
	    {params::LOCAL_OSC_A_WAVE_INDEX, sources[0].oscType != OscType::SINE},
	    {params::LOCAL_OSC_B_WAVE_INDEX, sources[1].oscType != OscType::SINE},
	}};
	PatchCableSet* patchCableSet = modelStack->paramManager->getPatchCableSet();
	std::array<int32_t, 4> missing{}; // the ids of the routes this clip lacks
	size_t count = 0;
	for (const auto [p, wanted] : cables) {
		ParamDescriptor destination;
		destination.setToHaveParamOnly(p);
		if (wanted && patchCableSet->getPatchCableIndex(PatchSource::VELOCITY, destination) == 255) {
			ParamDescriptor route;
			route.setToHaveParamAndSource(p, PatchSource::VELOCITY);
			missing.at(count++) = static_cast<int32_t>(route.data);
		}
	}
	if (count == 0) {
		return Error::NONE;
	}
	// As for a template (deluge::soundTemplateFits()): a slot in this clip for each route, memory for rebuilding its
	// patching, and with Track Link, where adding a route creates it in every clip sharing the sound, room in each of
	// those. Reserved until the cables are added
	PatchingReservation reservation;
	Error error = Error::NONE;
	if (patchCableSet->numPatchCables + static_cast<int32_t>(count) > kMaxNumPatchCables) {
		error = Error::TOO_MANY_PATCH_CABLES;
	}
	else if (!reservation.add(patchCableSet)) {
		error = Error::INSUFFICIENT_RAM;
	}
	else {
		error = Output::linkedRoutesFit(modelStack, std::span(missing).first(count), nullptr, reservation);
	}
	if (error != Error::NONE) {
		return error;
	}
	for (const auto [p, wanted] : cables) {
		if (wanted) {
			addCableIfMissing(modelStack, PatchSource::VELOCITY, p, kPhysicalVelocityCable, Polarity::UNIPOLAR);
		}
	}
	return Error::NONE;
}

Error Sound::changeSynthMode(SynthMode value, Song* song, ModelStackWithThreeMainThings* modelStack) {
	// Read before setSynthMode() changes it: a sound already in the physical mode keeps the cables it has
	const bool entering = value == SynthMode::PHYSICAL && synthMode != SynthMode::PHYSICAL;
	const bool leaving = value != SynthMode::PHYSICAL && synthMode == SynthMode::PHYSICAL;
	setSynthMode(value, song);
	if (entering && modelStack != nullptr) {
		return setupPhysicalPatching(modelStack);
	}
	if (leaving && modelStack != nullptr) {
		// What setupPhysicalPatching() set goes back to a new sound's (initParams()), and its cables go
		constexpr int32_t off = std::numeric_limits<int32_t>::min();
		for (const auto [p, reset] : std::initializer_list<std::pair<int32_t, int32_t>>{
		         {params::LOCAL_CARRIER_0_FEEDBACK, off},
		         {params::LOCAL_CARRIER_1_FEEDBACK, off},
		         {params::LOCAL_MODULATOR_0_PHASE_WIDTH, 0},
		         {params::LOCAL_MODULATOR_1_PHASE_WIDTH, 0},
		         {params::LOCAL_MODULATOR_0_VOLUME, off},
		         {params::LOCAL_MODULATOR_1_VOLUME, off},
		     }) {
			ModelStackWithAutoParam* param = modelStack->getPatchedAutoParamFromId(p);
			if (param->autoParam != nullptr) {
				param->paramCollection->setValueFromControl(reset, param);
			}
		}
		for (const int32_t p : {params::LOCAL_OSC_A_PHASE_WIDTH, params::LOCAL_OSC_B_PHASE_WIDTH,
		                        params::LOCAL_OSC_A_WAVE_INDEX, params::LOCAL_OSC_B_WAVE_INDEX}) {
			ParamDescriptor cable;
			cable.setToHaveParamAndSource(p, PatchSource::VELOCITY);
			ModelStackWithAutoParam* param = modelStack->getPatchCableAutoParamFromId(static_cast<int32_t>(cable.data));
			if (param->autoParam != nullptr) {
				param->paramCollection->setValueFromControl(0, param);
				// Without Track Link, one the preset has stays at 0
				modelStack->paramManager->getPatchCableSet()->deleteRoute(param, static_cast<int32_t>(cable.data));
			}
		}
	}
	return Error::NONE;
}

// May change mod knob functions. You must update mod knob levels after calling this. A user's edit goes through
// changeSynthMode(), which also adds the physical mode's cables
void Sound::setSynthMode(SynthMode value, Song* song) {

	killAllVoices(); // This saves a lot of potential problems, to do with samples playing. E002 was being caused

	SynthMode oldSynthMode = synthMode;
	writeSynthMode(value);

	if (synthMode != oldSynthMode) {
		// Change mod knob functions over. Switching *from* FM...
		switch (oldSynthMode) {
		case SynthMode::FM:
			for (int32_t f = 0; f < kNumModButtons; f++) {
				if (modKnobs[f][0].paramDescriptor.isSetToParamWithNoSource(params::LOCAL_MODULATOR_1_VOLUME)
				    && modKnobs[f][1].paramDescriptor.isSetToParamWithNoSource(params::LOCAL_MODULATOR_0_VOLUME)) {
					modKnobs[f][0].paramDescriptor.setToHaveParamOnly(params::LOCAL_LPF_RESONANCE);
					modKnobs[f][1].paramDescriptor.setToHaveParamOnly(params::LOCAL_LPF_FREQ);
				}
			}
			// switch the filters back on if needed
			if (lpfMode == FilterMode::OFF) {
				lpfMode = FilterMode::TRANSISTOR_24DB;
			}
			if (hpfMode == FilterMode::OFF) {
				hpfMode = FilterMode::HPLADDER;
			}
			break;
		case SynthMode::KEOS:
			// the mode switches the filters off entering it (the engine has its own): switch them back on
			if (lpfMode == FilterMode::OFF) {
				lpfMode = FilterMode::TRANSISTOR_24DB;
			}
			if (hpfMode == FilterMode::OFF) {
				hpfMode = FilterMode::HPLADDER;
			}
			break;
		case SynthMode::SUBTRACTIVE:
		case SynthMode::RINGMOD:
		case SynthMode::VIRTUAL_ANALOG: // keeps the mod knobs and filters as they are
		case SynthMode::PHYSICAL:
			break;
		}

		// ... and switching *to* FM
		switch (synthMode) {
		case SynthMode::FM:
			for (int32_t f = 0; f < kNumModButtons; f++) {
				if (modKnobs[f][0].paramDescriptor.isJustAParam() && modKnobs[f][1].paramDescriptor.isJustAParam()) {
					int32_t p0 = modKnobs[f][0].paramDescriptor.getJustTheParam();
					int32_t p1 = modKnobs[f][1].paramDescriptor.getJustTheParam();

					if ((p0 == params::LOCAL_LPF_RESONANCE || p0 == params::LOCAL_HPF_RESONANCE
					     || p0 == params::UNPATCHED_START + params::UNPATCHED_BASS)
					    && (p1 == params::LOCAL_LPF_FREQ || p1 == params::LOCAL_HPF_FREQ
					        || p1 == params::UNPATCHED_START + params::UNPATCHED_TREBLE)) {
						modKnobs[f][0].paramDescriptor.setToHaveParamOnly(params::LOCAL_MODULATOR_1_VOLUME);
						modKnobs[f][1].paramDescriptor.setToHaveParamOnly(params::LOCAL_MODULATOR_0_VOLUME);
					}
				}
			}
			// switch the filters off so they don't render unless deliberately enabled
			lpfMode = FilterMode::OFF;
			hpfMode = FilterMode::OFF;
			break;
		case SynthMode::VIRTUAL_ANALOG:
			// saw oscillators, each FM'd by its warper at ratio 1.00, through a lowpass gate: a complex oscillator's
			// classic partner. The HPF slot stays an SVF band, which costs nothing until its knob comes up from the
			// bottom (Sound::render skips it there)
			for (Source& source : sources) {
				source.setOscType(OscType::SAW);
			}
			analogWarpTypes.fill(AnalogWarpType::FM);
			analogWarpRatios.fill(100); // 1.00
			analogWarpDetunes.fill(0);
			lpfMode = FilterMode::LPG;
			hpfMode = FilterMode::SVF_BAND;
			break;
		case SynthMode::PHYSICAL:
			// A plucked string, and a struck bar on the second source (silent until its volume comes up), through a
			// lowpass gate, as the virtual analog mode
			sources[0].setOscType(OscType::SAW);  // pluck
			sources[1].setOscType(OscType::SINE); // strike
			analogWarpTypes = {AnalogWarpType::STRING, AnalogWarpType::BAR};
			analogWarpRatios.fill(100); // 1.00
			analogWarpDetunes.fill(0);
			// Each exciter into its own resonator. A saved sound reads its routing without coming through here
			physicalRouting = PhysicalRouting::PAIRS;
			lpfMode = FilterMode::LPG;
			hpfMode = FilterMode::SVF_BAND;
			// No unison yet: a physical voice's parts cost far more than a subtractive one's (the voices are killed)
			setNumUnison(1, nullptr);
			break;
		case SynthMode::KEOS:
			// The engine owns its own oscillators, filter and envelopes: the Deluge's filters switch off so the sound
			// passes only through the engine's SVF (the LPF knobs stand in for its cutoff and resonance until the
			// mode's own params land), and unison pins to 1 — the engine's voice is one note's state
			lpfMode = FilterMode::OFF;
			hpfMode = FilterMode::OFF;
			setNumUnison(1, nullptr);
			break;
		case SynthMode::SUBTRACTIVE:
		case SynthMode::RINGMOD:
			break;
		}
	}

	// in Sound::maySourcePatchToParam, the filter mode is checked to determine if patch cables are allowed
	// Setup patching after changing filter mode above to ensure PatchCableAcceptance is correctly determined
	setupPatchingForAllParamManagers(song);
}

void Sound::writeSynthMode(SynthMode value) {
	numPhysical_ +=
	    static_cast<int32_t>(value == SynthMode::PHYSICAL) - static_cast<int32_t>(synthMode == SynthMode::PHYSICAL);
	synthMode = value;
}

void Sound::setModulatorTranspose(int32_t m, int32_t value, ModelStackWithSoundFlags* modelStack) {
	modulatorTranspose[m] = value;
	recalculateAllVoicePhaseIncrements(modelStack);
}

void Sound::setModulatorCents(int32_t m, int32_t value, ModelStackWithSoundFlags* modelStack) {
	modulatorCents[m] = value;
	recalculateModulatorTransposer(m, modelStack);
}

// Can handle NULL modelStack, which you'd only want to do if no Voices active
void Sound::recalculateModulatorTransposer(uint8_t m, ModelStackWithSoundFlags* modelStack) {
	modulatorTransposers[m].setup((int32_t)modulatorCents[m] * 42949672);
	recalculateAllVoicePhaseIncrements(modelStack); // Can handle NULL
}

// Can handle NULL modelStack, which you'd only want to do if no Voices active
void Sound::recalculateAllVoicePhaseIncrements(ModelStackWithSoundFlags* modelStack) {

	if (voices_.empty() || modelStack == nullptr) {
		return; // These two "should" always be false in tandem...
	}

	for (const ActiveVoice& voice : voices_) {
		voice->calculatePhaseIncrements(modelStack);
	}
}

void Sound::setNumUnison(int32_t newNum, ModelStackWithSoundFlags* modelStack) {
	// No unison in the modes whose engine owns the voice's state (physical, keos), whoever asks (a kit's
	// affect-entire edit reaches their drums too)
	newNum = synth_mode::allowsUnison(synthMode) ? std::clamp(newNum, 1_i32, (int32_t)kMaxNumVoicesUnison) : 1;
	int32_t oldNum = numUnison;

	numUnison = newNum;
	setupUnisonDetuners(modelStack); // Can handle NULL. Also calls recalculateAllVoicePhaseIncrements()
	setupUnisonStereoSpread();
	calculateEffectiveVolume();

	// Effective volume has changed. Need to pass that change onto Voices
	for (const ActiveVoice& voice : voices_) {
		// Parts from oldNum up weren't set up by this Voice's note-on, so their state is stale or uninitialised (the
		// count can also jump by more than one, e.g. with affect-entire on a kit). Start them like the last existing
		// part. Samples and DX7 need per-part resources (a VoiceSample, a DxVoice) that the part doesn't have, so
		// they start inactive - samples are set up below, a DX7 part sounds from the next note.
		for (int32_t u = std::max(oldNum, 1_i32); u < newNum; u++) {
			for (int32_t s = 0; s < kNumSources; s++) {
				VoiceUnisonPartSource& newPart = voice->unisonParts[u].sources[s];
				VoiceUnisonPartSource const& oldPart = voice->unisonParts[oldNum - 1].sources[s];
				bool needsOwnResources = sources[s].oscType == OscType::SAMPLE || sources[s].oscType == OscType::DX7;
				newPart.active = oldPart.active && !needsOwnResources;
				newPart.oscPos = oldPart.oscPos;
				newPart.oscAux = oldPart.oscAux; // a supersaw's side phases, or the virtual analog units
				newPart.phaseIncrementStoredValue = oldPart.phaseIncrementStoredValue;
				newPart.carrierFeedback = oldPart.carrierFeedback;
			}
		}

		if (synth_mode::allowsSampleOscillators(synthMode)) {
			for (int32_t s = 0; s < kNumSources; s++) {
				bool sourceEverActive = voice->noteLocks.sourceEverActive(modelStack, s);

				if (sourceEverActive && synth_mode::mayHaveResourceOscillators(synthMode)
				    && sources[s].oscType == OscType::SAMPLE && voice->guides[s].audioFileHolder
				    && voice->guides[s].audioFileHolder->audioFile) {

					// Ping-pong only bounces with one unison part (they share the guide), so this note now just loops
					if (newNum > 1) {
						voice->guides[s].pingpongAllowed = false;
					}

					// For samples, set the current play pos for each new unison part, if num unison went up
					for (int32_t u = std::max(oldNum, 1_i32); u < newNum; u++) {

						VoiceUnisonPartSource* newPart = &voice->unisonParts[u].sources[s];
						VoiceUnisonPartSource* oldPart = &voice->unisonParts[oldNum - 1].sources[s];

						newPart->active = oldPart->active;

						if (newPart->active) {
							newPart->voiceSample = AudioEngine::solicitVoiceSample();
							if (newPart->voiceSample == nullptr) {
								newPart->active = false;
								continue;
							}

							VoiceSample& newVoiceSample = *newPart->voiceSample;
							VoiceSample& oldVoiceSample = *oldPart->voiceSample;

							// Just clones the SampleLowLevelReader stuff - assign through the base subobject so this
							// can't slice via the implicit VoiceSample(SampleLowLevelReader&&) conversion and clobber
							// the derived members (timeStretcher/cache). See the matching guard in
							// TimeStretcher::hopEnd.
							static_cast<SampleLowLevelReader&>(newVoiceSample) = SampleLowLevelReader(oldVoiceSample);
							newVoiceSample.pendingSamplesLate = oldVoiceSample.pendingSamplesLate;
							newVoiceSample.doneFirstRenderYet = true;

							// Don't do any caching for new part. Old parts will stop using their cache anyway
							// because their pitch will have changed
							newVoiceSample.stopUsingCache(
							    &voice->guides[s], (Sample*)voice->guides[s].audioFileHolder->audioFile,
							    voice->getPriorityRating(),
							    voice->guides[s].getLoopingType(sources[s]) == LoopType::LOW_LEVEL);
							// TODO: should really check success of that...
						}
					}

					// Release the removed parts' samples, if num unison went down
					for (int32_t u = newNum; u < oldNum; u++) {
						for (int32_t l = 0; l < kNumClustersLoadedAhead; l++) {
							voice->unisonParts[u].sources[s].unassign(false);
						}
					}
				}
			}
		}
	}
}

void Sound::setUnisonDetune(int32_t newAmount, ModelStackWithSoundFlags* modelStack) {
	unisonDetune = newAmount;
	setupUnisonDetuners(modelStack); // Can handle NULL
}

void Sound::setUnisonStereoSpread(int32_t newAmount) {
	unisonStereoSpread = newAmount;
	setupUnisonStereoSpread();
}

bool Sound::anyNoteIsOn() {

	ArpeggiatorSettings* arpSettings = getArpSettings();

	if (arpSettings != nullptr && arpSettings->mode != ArpMode::OFF) {
		return (getArp()->hasAnyInputNotesActive());
	}

	return !voices_.empty();
}

bool Sound::hasFilters() {
	return (lpfMode != FilterMode::OFF || hpfMode != FilterMode::OFF);
}

bool Sound::readParamsFromFile(Deserializer& reader, ParamManagerForTimeline* paramManager,
                               int32_t readAutomationUpToPos) {
	char const* tagName;
	bool read_arp_rate = false;
	reader.match('{');
	while (*(tagName = reader.readNextTagOrAttributeName())) {
		read_arp_rate = read_arp_rate || strcmp(tagName, "arpeggiatorRate") == 0;
		if (readParamTagFromFile(reader, tagName, paramManager, readAutomationUpToPos)) {}
		else {
			reader.exitTag(tagName);
		}
	}
	reader.match('}');
	return read_arp_rate;
}

// paramManager only required for old old song files, or for presets (because you'd be wanting to extract the
// defaultParams into it) arpSettings optional - no need if you're loading a new V2.0+ song where Instruments are all
// separate from Clips and won't store any arp stuff
Error Sound::readFromFile(Deserializer& reader, ModelStackWithModControllable* modelStack,
                          int32_t readAutomationUpToPos, ArpeggiatorSettings* arpSettings) {

	modulatorTranspose[1] = 0;
	oscRetriggerPhase.fill(0);
	modulatorRetriggerPhase.fill(0);
	effectsLastTime.set(EffectStage::COMPRESSOR); // Its threshold may be read

	char const* tagName;

	ParamManagerForTimeline paramManager;

	while (*(tagName = reader.readNextTagOrAttributeName())) {
		Error result = readTagFromFileOrError(reader, tagName, &paramManager, readAutomationUpToPos, arpSettings,
		                                      modelStack->song);
		if (result == Error::NONE) {}
		else if (result != Error::RESULT_TAG_UNUSED) {
			return result;
		}
		else {
			reader.exitTag(tagName);
		}
	}

	// old FM patches can have a filter mode saved in them even though it wouldn't have rendered at the time
	if (synthMode == SynthMode::FM && song_firmware_version < FirmwareVersion::community({1, 2, 0})) {
		hpfMode = FilterMode::OFF;
		lpfMode = FilterMode::OFF;
	}

	// If we actually got a paramManager, we can do resonance compensation on it
	if (paramManager.containsAnyMainParamCollections()) {
		if (song_firmware_version < FirmwareVersion::official({1, 2, 0})) {
			compensateVolumeForResonance(modelStack->addParamManager(&paramManager));
		}

		// Before 1.5, an unsynced arp rate's number meant a different rate, which a song converts as it loads. A
		// synth's clips convert theirs as they're read (InstrumentClip::readFromFile()). Convert the synth's own here,
		// as it's read, like the conversions above, before backing it up takes it as the baseline of its clips' values.
		// A clip taking these, without a rate of its own, converts them only if its own arp needs it and this didn't.
		if (song_firmware_version
		        < FirmwareVersion::official({.major = 1, .minor = 5, .patch = 0, .pre_release = "pretest"})
		    && !isDrum() && modelStack->song == preLoadedSong && !preLoadedSongIsComplete && arpSettings != nullptr
		    && arpSettings->mode != ArpMode::OFF && arpSettings->syncLevel == SYNC_LEVEL_NONE) {
			paramManager.getPatchedParamSet()->params[params::GLOBAL_ARP_RATE].shiftValues((1 << 30) + (1 << 28));
		}

		// After the conversions above and before the default cables: their amounts are converted as they're added
		paramManager.getPatchCableSet()->convertLegacyUnipolarCables(paramManager, readAutomationUpToPos);

		possiblySetupDefaultExpressionPatching(&paramManager);

		// And, we file it with the Song
		modelStack->song->backUpParamManager(this, (Clip*)modelStack->getTimelineCounterAllowNull(), &paramManager,
		                                     true);
	}

	doneReadingFromFile();

	// Ensure all MIDI knobs reference correct volume...
	for (MIDIKnob& knob : midi_knobs) {
		ensureKnobReferencesCorrectVolume(knob);
	}

	return Error::NONE;
}

Error Sound::createParamManagerForLoading(ParamManagerForTimeline* paramManager) {

	Error error = paramManager->setupWithPatching();
	if (error != Error::NONE) {
		return error;
	}

	initParams(paramManager);

	paramManager->getUnpatchedParamSet()->params[params::UNPATCHED_SIDECHAIN_SHAPE].setCurrentValueBasicForSetup(
	    2147483647); // Hmm, why this here? Obviously I had some reason...
	return Error::NONE;
}

void Sound::compensateVolumeForResonance(ModelStackWithThreeMainThings* modelStack) {

	// If it was an old-firmware file, we need to compensate for resonance
	if (song_firmware_version < FirmwareVersion::official({1, 2, 0}) && synthMode != SynthMode::FM) {
		if (modelStack->paramManager->resonanceBackwardsCompatibilityProcessed) {
			return;
		}

		modelStack->paramManager->resonanceBackwardsCompatibilityProcessed = true;

		PatchedParamSet* patchedParams = modelStack->paramManager->getPatchedParamSet();

		int32_t compensation = interpolateTableSigned(
		    modelStack->paramManager->getPatchedValueForRender(params::LOCAL_LPF_RESONANCE) + 2147483648, 32,
		    oldResonanceCompensation, 3);
		float compensationDB = (float)compensation / (1024 << 16);

		if (compensationDB > 0.1) {
			// Uart::print("compensating dB: ");
			// Uart::println((int32_t)(compensationDB * 100));
			patchedParams->shiftParamVolumeByDB(params::GLOBAL_VOLUME_POST_FX, compensationDB);
		}

		ModelStackWithParamCollection* modelStackWithParamCollection =
		    modelStack->paramManager->getPatchCableSet(modelStack);

		PatchCableSet* patchCableSet = (PatchCableSet*)modelStackWithParamCollection->paramCollection;

		patchCableSet->setupPatching(
		    modelStackWithParamCollection); // So that we may then call doesParamHaveSomethingPatchedToIt(), below

		// If no LPF on, and resonance is at 50%, set it to 0%
		if (!patchCableSet->doesParamHaveSomethingPatchedToIt(params::LOCAL_LPF_FREQ)
		    && !patchedParams->params[params::LOCAL_LPF_FREQ].isAutomated()
		    && modelStack->paramManager->getPatchedValueForRender(params::LOCAL_LPF_FREQ) >= 2147483602
		    && !patchedParams->params[params::LOCAL_LPF_RESONANCE].isAutomated()
		    && modelStack->paramManager->getPatchedValueForRender(params::LOCAL_LPF_RESONANCE) <= 0
		    && modelStack->paramManager->getPatchedValueForRender(params::LOCAL_LPF_RESONANCE) >= -23) {
			patchedParams->params[params::LOCAL_LPF_RESONANCE].setCurrentValueBasicForSetup(-2147483648);
		}
	}
}

// paramManager only required for old old song files
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wstack-usage="
/**
 * Reads the parameters from the reader's current file into paramManager
 * stack usage would be unbounded if file contained infinite tags
 */
Error Sound::readSourceFromFile(Deserializer& reader, int32_t s, ParamManagerForTimeline* paramManager,
                                int32_t readAutomationUpToPos) {

	Source* source = &sources[s];

	char const* tagName;
	while (*(tagName = reader.readNextTagOrAttributeName())) {
		if (!strcmp(tagName, "type")) {
			source->setOscType(stringToOscType(reader.readTagOrAttributeValue()));
			reader.exitTag("type");
		}
		else if (!strcmp(tagName, "phaseWidth")) {
			ENSURE_PARAM_MANAGER_EXISTS
			patchedParams->readParam(reader, patchedParamsSummary, params::LOCAL_OSC_A_PHASE_WIDTH + s,
			                         readAutomationUpToPos);
			reader.exitTag("phaseWidth");
		}
		else if (!strcmp(tagName, "volume")) {
			ENSURE_PARAM_MANAGER_EXISTS
			patchedParams->readParam(reader, patchedParamsSummary, params::LOCAL_OSC_A_VOLUME + s,
			                         readAutomationUpToPos);
			reader.exitTag("volume");
		}
		else if (!strcmp(tagName, "transpose")) {
			source->transpose = reader.readTagOrAttributeValueInt();
			reader.exitTag("transpose");
		}
		else if (!strcmp(tagName, "cents")) {
			source->cents = reader.readTagOrAttributeValueInt();
			reader.exitTag("cents");
		}
		// Deliberately not called "volume": at this level that name is already the oscillator's own
		// LOCAL_OSC_x_VOLUME param, read a few branches above.
		else if (!strcmp(tagName, "variantVolume")) {
			MultiRange* range = source->hasMultisampleRanges() ? source->getOrCreateFirstRange() : nullptr;
			if (range != nullptr) {
				((SampleHolderForVoice*)range->getAudioFileHolder())->volume =
				    readVariantVolumeFromFile(reader, tagName);
			}
			else {
				reader.exitTag(tagName);
			}
		}
		else if (!strcmp(tagName, "loopMode")) {
			source->repeatMode = static_cast<SampleRepeatMode>(reader.readTagOrAttributeValueInt());
			source->repeatMode = std::min(source->repeatMode, static_cast<SampleRepeatMode>(kNumRepeatModes - 1));
			reader.exitTag("loopMode");
		}
		else if (!strcmp(tagName, "loopCrossfadeMs")) {
			source->loopCrossfadeMs = std::clamp<int32_t>(reader.readTagOrAttributeValueInt(), 0, kMaxLoopCrossfadeMs);
			reader.exitTag("loopCrossfadeMs");
		}
		else if (!strcmp(tagName, "oscillatorSync")) {
			int32_t value = reader.readTagOrAttributeValueInt();
			oscillatorSync = (value != 0);
			reader.exitTag("oscillatorSync");
		}
		else if (!strcmp(tagName, "reversed")) {
			source->sampleControls.reversed = reader.readTagOrAttributeValueInt();
			reader.exitTag("reversed");
		}
		else if (!strcmp(tagName, "dx7patch")) {
			DxPatch* patch = source->ensureDxPatch();
			if (patch == nullptr) {
				return Error::INSUFFICIENT_RAM;
			}
			int len = reader.readTagOrAttributeValueHexBytes(patch->params, 156);
			reader.exitTag("dx7patch");
		}
		else if (!strcmp(tagName, "dx7randomdetune")) {
			DxPatch* patch = source->ensureDxPatch();
			if (patch == nullptr) {
				return Error::INSUFFICIENT_RAM;
			}
			patch->random_detune = reader.readTagOrAttributeValueInt();
			reader.exitTag("dx7randomdetune");
		}
		else if (!strcmp(tagName, "dx7enginemode")) {
			DxPatch* patch = source->ensureDxPatch();
			if (patch == nullptr) {
				return Error::INSUFFICIENT_RAM;
			}
			patch->setEngineMode(reader.readTagOrAttributeValueInt());
			reader.exitTag("dx7enginemode");
		}
		/*
		else if (!strcmp(tagName, "sampleSync")) {
		    source->sampleSync = stringToBool(reader.readTagContents());
		    reader.exitTag("sampleSync");
		}
		*/
		else if (!strcmp(tagName, "timeStretchEnable")) {
			source->sampleControls.pitchAndSpeedAreIndependent = reader.readTagOrAttributeValueInt();
			reader.exitTag("timeStretchEnable");
		}
		else if (!strcmp(tagName, "timeStretchAmount")) {
			source->timeStretchAmount = reader.readTagOrAttributeValueInt();
			reader.exitTag("timeStretchAmount");
		}
		else if (!strcmp(tagName, "linearInterpolation")) {
			if (reader.readTagOrAttributeValueInt()) {
				source->sampleControls.interpolationMode = InterpolationMode::LINEAR;
			}
			reader.exitTag("linearInterpolation");
		}
		else if (!strcmp(tagName, "retrigPhase")) {
			oscRetriggerPhase[s] = reader.readTagOrAttributeValueInt();
			reader.exitTag("retrigPhase");
		}
		else if (!strcmp(tagName, "fileName")) {

			MultiRange* range = source->getOrCreateFirstRange();
			if (!range) {
				return Error::INSUFFICIENT_RAM;
			}

			reader.readTagOrAttributeValueString(&range->getAudioFileHolder()->filePath);

			reader.exitTag("fileName");
		}
		else if (!strcmp(tagName, "zone")) {

			MultisampleRange* range = (MultisampleRange*)source->getOrCreateFirstRange();
			if (!range) {
				return Error::INSUFFICIENT_RAM;
			}

			range->sampleHolder.startMSec = 0;
			range->sampleHolder.endMSec = 0;
			range->sampleHolder.startPos = 0;
			range->sampleHolder.endPos = 0;
			reader.match('{');

			while (*(tagName = reader.readNextTagOrAttributeName())) {
				if (!strcmp(tagName, "startSeconds")) {
					range->sampleHolder.startMSec += reader.readTagOrAttributeValueInt() * 1000;
					reader.exitTag("startSeconds");
				}
				else if (!strcmp(tagName, "startMilliseconds")) {
					range->sampleHolder.startMSec += reader.readTagOrAttributeValueInt();
					reader.exitTag("startMilliseconds");
				}
				else if (!strcmp(tagName, "endSeconds")) {
					range->sampleHolder.endMSec += reader.readTagOrAttributeValueInt() * 1000;
					reader.exitTag("endSeconds");
				}
				else if (!strcmp(tagName, "endMilliseconds")) {
					range->sampleHolder.endMSec += reader.readTagOrAttributeValueInt();
					reader.exitTag("endMilliseconds");
				}

				else if (!strcmp(tagName, "startSamplePos")) {
					range->sampleHolder.startPos = reader.readTagOrAttributeValueInt();
					reader.exitTag("startSamplePos");
				}
				else if (!strcmp(tagName, "endSamplePos")) {
					range->sampleHolder.endPos = reader.readTagOrAttributeValueInt();
					reader.exitTag("endSamplePos");
				}

				else if (!strcmp(tagName, "startLoopPos")) {
					range->sampleHolder.loopStartPos = reader.readTagOrAttributeValueInt();
					reader.exitTag("startLoopPos");
				}
				else if (!strcmp(tagName, "endLoopPos")) {
					range->sampleHolder.loopEndPos = reader.readTagOrAttributeValueInt();
					reader.exitTag("endLoopPos");
				}

				else {
					reader.exitTag(tagName);
				}
			}
			reader.exitTag("zone", true);
		}
		// Round-robin data belongs to a sample oscillator. A file that carries it on a wavetable one -
		// hand-edited, truncated, or written by other firmware - would otherwise have us cast a
		// MultiWaveTableRange and write round-robin fields straight over the wavetable holder, so skip
		// it like any unrecognised tag. See Source::hasMultisampleRanges().
		else if (!strcmp(tagName, "roundRobinAlternates")) {
			if (!source->hasMultisampleRanges()) {
				reader.exitTag(tagName);
			}
			else {
				MultisampleRange* range = (MultisampleRange*)source->getOrCreateFirstRange();
				if (!range) {
					return Error::INSUFFICIENT_RAM;
				}

				Error error = readSampleTable(reader, range);
				if (error != Error::NONE) {
					return error;
				}
			}
		}
		else if (!strcmp(tagName, "rrMode")) {
			if (!source->hasMultisampleRanges()) {
				reader.exitTag(tagName);
			}
			else {
				MultisampleRange* range = (MultisampleRange*)source->getOrCreateFirstRange();
				if (!range) {
					return Error::INSUFFICIENT_RAM;
				}
				range->rrMode = (MultisampleRange::RRMode)readRRModeFromFile(reader, tagName);
			}
		}
		// Velocity ranges live in the round-robin alternates table, which overlaps the wavetable holder.
		// A file carrying them on a wavetable oscillator would have setVelocityRange() allocate that
		// table and write over the holder, so skip them like any unrecognised tag. See
		// Source::hasMultisampleRanges().
		else if (!strcmp(tagName, "velocityRangeMin")) {
			if (!source->hasMultisampleRanges()) {
				reader.exitTag(tagName);
			}
			else {
				MultisampleRange* range = (MultisampleRange*)source->getOrCreateFirstRange();
				if (!range) {
					return Error::INSUFFICIENT_RAM;
				}
				uint8_t min = readVelocityRangeFromFile(reader, tagName, MultisampleRange::kDefaultVelocityMin);
				range->setVelocityRange(0, min, range->getVelocityRangeMax(0));
			}
		}
		else if (!strcmp(tagName, "velocityRangeMax")) {
			if (!source->hasMultisampleRanges()) {
				reader.exitTag(tagName);
			}
			else {
				MultisampleRange* range = (MultisampleRange*)source->getOrCreateFirstRange();
				if (!range) {
					return Error::INSUFFICIENT_RAM;
				}
				uint8_t max = readVelocityRangeFromFile(reader, tagName, MultisampleRange::kDefaultVelocityMax);
				range->setVelocityRange(0, range->getVelocityRangeMin(0), max);
			}
		}
		else if (!strcmp(tagName, "sampleRanges") || !strcmp(tagName, "wavetableRanges")) {
			reader.match('[');
			while (reader.match('{') && *(tagName = reader.readNextTagOrAttributeName())) {

				if (!strcmp(tagName, "sampleRange") || !strcmp(tagName, "wavetableRange")) {
					// is a sampleRange or wavetableRange

					char tempMemory[source->ranges.elementSize];

					MultiRange* tempRange;
					if (source->oscType == OscType::WAVETABLE) {
						tempRange = new (tempMemory) MultiWaveTableRange();
					}
					else {
						tempRange = new (tempMemory) MultisampleRange();
					}

					AudioFileHolder* holder = tempRange->getAudioFileHolder();
					reader.match('{');
					while (*(tagName = reader.readNextTagOrAttributeName())) {

						if (!strcmp(tagName, "fileName")) {
							reader.readTagOrAttributeValueString(&holder->filePath);
							reader.exitTag("fileName");
						}
						else if (!strcmp(tagName, "rangeTopNote")) {
							tempRange->topNote = reader.readTagOrAttributeValueInt();
							reader.exitTag("rangeTopNote");
						}
						else if (source->oscType != OscType::WAVETABLE) {
							if (!strcmp(tagName, "zone")) {
								reader.match('{');
								while (*(tagName = reader.readNextTagOrAttributeName())) {
									if (!strcmp(tagName, "startSamplePos")) {
										((SampleHolder*)holder)->startPos = reader.readTagOrAttributeValueInt();
										reader.exitTag("startSamplePos");
									}
									else if (!strcmp(tagName, "endSamplePos")) {
										((SampleHolder*)holder)->endPos = reader.readTagOrAttributeValueInt();
										reader.exitTag("endSamplePos");
									}

									else if (!strcmp(tagName, "startLoopPos")) {
										((SampleHolderForVoice*)holder)->loopStartPos =
										    reader.readTagOrAttributeValueInt();
										reader.exitTag("startLoopPos");
									}
									else if (!strcmp(tagName, "endLoopPos")) {
										((SampleHolderForVoice*)holder)->loopEndPos =
										    reader.readTagOrAttributeValueInt();
										reader.exitTag("endLoopPos");
									}
									else {
										reader.exitTag(tagName);
									}
								}
								reader.exitTag("zone", true);
							}
							else if (!strcmp(tagName, "transpose")) {
								((SampleHolderForVoice*)holder)->transpose = reader.readTagOrAttributeValueInt();
								reader.exitTag("transpose");
							}
							else if (!strcmp(tagName, "cents")) {
								((SampleHolderForVoice*)holder)->setCents(reader.readTagOrAttributeValueInt());
								reader.exitTag("cents");
							}
							else if (!strcmp(tagName, "velocityRangeMin")) {
								auto* msRange = (MultisampleRange*)tempRange;
								uint8_t min =
								    readVelocityRangeFromFile(reader, tagName, MultisampleRange::kDefaultVelocityMin);
								msRange->setVelocityRange(0, min, msRange->getVelocityRangeMax(0));
							}
							else if (!strcmp(tagName, "velocityRangeMax")) {
								auto* msRange = (MultisampleRange*)tempRange;
								uint8_t max =
								    readVelocityRangeFromFile(reader, tagName, MultisampleRange::kDefaultVelocityMax);
								msRange->setVelocityRange(0, msRange->getVelocityRangeMin(0), max);
							}
							else if (!strcmp(tagName, "variantVolume")) {
								((SampleHolderForVoice*)holder)->volume = readVariantVolumeFromFile(reader, tagName);
							}
							else if (!strcmp(tagName, "roundRobinAlternates")) {
								Error error = readSampleTable(reader, (MultisampleRange*)tempRange);
								if (error != Error::NONE) {
									tempRange->~MultiRange();
									return error;
								}
							}
							else if (!strcmp(tagName, "rrMode")) {
								((MultisampleRange*)tempRange)->rrMode =
								    (MultisampleRange::RRMode)readRRModeFromFile(reader, tagName);
							}
							else {
								goto justExitTag;
							}
						}
						else {
justExitTag:
							reader.exitTag(tagName);
						}
					}

					int32_t i = source->ranges.search(tempRange->topNote, GREATER_OR_EQUAL);
					Error error;

					// Ensure no duplicate topNote.
					if (i < source->ranges.getNumElements()) {
						MultisampleRange* existingRange = (MultisampleRange*)source->ranges.getElementAddress(i);
						if (existingRange->topNote == tempRange->topNote) {
							error = Error::FILE_CORRUPTED;
							goto gotError;
						}
					}

					error = source->ranges.insertAtIndex(i);
					if (error != Error::NONE) {
gotError:
						tempRange->~MultiRange();
						return error;
					}

					void* destinationRange = (MultisampleRange*)source->ranges.getElementAddress(i);
					memcpy(destinationRange, tempRange, source->ranges.elementSize);
					reader.match('}');          // exit value object
					reader.exitTag(NULL, true); // exit box.
				}
				else {
					reader.exitTag();
				}
			}

			reader.exitTag();
			reader.match(']');
		}
		else {
			reader.exitTag();
		}
	}

	return Error::NONE;
}
#pragma GCC diagnostic pop

void Sound::writeWarbleVersion(Serializer& writer, LFO_ID lfoId) {
	if (lfoConfig[lfoId].waveType == LFOType::WARBLER) {
		writer.writeAttribute("warbleVersion", kWarbleVersion, false);
	}
}

void Sound::writeSourceToFile(Serializer& writer, int32_t s, char const* tagName) {

	Source* source = &sources[s];

	writer.writeOpeningTagBeginning(tagName);

	if (synth_mode::oscTypeApplies(synthMode)) {
		writer.writeAttribute("type", oscTypeToString(source->oscType));
	}

	// If (multi)sample...
	if (source->oscType == OscType::SAMPLE
	    && synth_mode::mayHaveResourceOscillators(
	        synthMode)) { // Don't combine this with the above "if" - there's an "else" below
		writer.writeAttribute("loopMode", util::to_underlying(source->repeatMode));
		if (source->loopCrossfadeMs) {
			writer.writeAttribute("loopCrossfadeMs", source->loopCrossfadeMs);
		}
		writer.writeAttribute("reversed", source->sampleControls.reversed);
		writer.writeAttribute("timeStretchEnable", source->sampleControls.pitchAndSpeedAreIndependent);
		writer.writeAttribute("timeStretchAmount", source->timeStretchAmount);
		if (source->sampleControls.interpolationMode == InterpolationMode::LINEAR) {
			writer.writeAttribute("linearInterpolation", 1);
		}

		int32_t numRanges = source->ranges.getNumElements();

		if (numRanges > 1) {
			writer.writeOpeningTagEnd();
			writer.writeArrayStart("sampleRanges");
		}

		for (int32_t e = 0; e < numRanges; e++) {
			MultisampleRange* range = (MultisampleRange*)source->ranges.getElement(e);

			if (numRanges > 1) {
				writer.writeOpeningTagBeginning("sampleRange", true);

				if (e != numRanges - 1) {
					writer.writeAttribute("rangeTopNote", range->topNote);
				}
			}

			writer.writeAttribute("fileName", range->sampleHolder.audioFile
			                                      ? range->sampleHolder.audioFile->filePath.get()
			                                      : range->sampleHolder.filePath.get());
			if (range->sampleHolder.transpose) {
				writer.writeAttribute("transpose", range->sampleHolder.transpose);
			}
			if (range->sampleHolder.cents) {
				writer.writeAttribute("cents", range->sampleHolder.cents);
			}
			if (range->getVelocityRangeMin(0) != MultisampleRange::kDefaultVelocityMin) {
				writer.writeAttribute("velocityRangeMin", range->getVelocityRangeMin(0));
			}
			if (range->getVelocityRangeMax(0) != MultisampleRange::kDefaultVelocityMax) {
				writer.writeAttribute("velocityRangeMax", range->getVelocityRangeMax(0));
			}
			if (range->sampleHolder.volume != kVariantVolumeUnity) {
				writer.writeAttribute("variantVolume", range->sampleHolder.volume);
			}

			writer.writeOpeningTagEnd();

			writer.writeOpeningTagBeginning("zone");
			writer.writeAttribute("startSamplePos", range->sampleHolder.startPos);
			writer.writeAttribute("endSamplePos", range->sampleHolder.endPos);
			if (range->sampleHolder.loopStartPos) {
				writer.writeAttribute("startLoopPos", range->sampleHolder.loopStartPos);
			}
			if (range->sampleHolder.loopEndPos) {
				writer.writeAttribute("endLoopPos", range->sampleHolder.loopEndPos);
			}
			writer.closeTag();

			if (range->rrMode != MultisampleRange::RRMode::Cycle) {
				writer.writeTag("rrMode", (int32_t)range->rrMode);
			}

			if (range->rrCount > 0) {
				writer.writeArrayStart("roundRobinAlternates");
				for (int32_t a = 0; a < range->rrCount; a++) {
					SampleHolderForVoice* alternateHolder = range->getVariantHolder(a + 1);
					if (!alternateHolder) {
						continue;
					}

					writer.writeOpeningTagBeginning("alternate", true);
					writer.writeAttribute("fileName", alternateHolder->audioFile
					                                      ? alternateHolder->audioFile->filePath.get()
					                                      : alternateHolder->filePath.get());
					if (alternateHolder->transpose) {
						writer.writeAttribute("transpose", alternateHolder->transpose);
					}
					if (alternateHolder->cents) {
						writer.writeAttribute("cents", alternateHolder->cents);
					}
					if (range->getVelocityRangeMin(a + 1) != MultisampleRange::kDefaultVelocityMin) {
						writer.writeAttribute("velocityRangeMin", range->getVelocityRangeMin(a + 1));
					}
					if (range->getVelocityRangeMax(a + 1) != MultisampleRange::kDefaultVelocityMax) {
						writer.writeAttribute("velocityRangeMax", range->getVelocityRangeMax(a + 1));
					}
					if (alternateHolder->volume != kVariantVolumeUnity) {
						writer.writeAttribute("variantVolume", alternateHolder->volume);
					}
					writer.writeOpeningTagEnd();

					writer.writeOpeningTagBeginning("zone");
					writer.writeAttribute("startSamplePos", alternateHolder->startPos);
					writer.writeAttribute("endSamplePos", alternateHolder->endPos);
					if (alternateHolder->loopStartPos) {
						writer.writeAttribute("startLoopPos", alternateHolder->loopStartPos);
					}
					if (alternateHolder->loopEndPos) {
						writer.writeAttribute("endLoopPos", alternateHolder->loopEndPos);
					}
					writer.closeTag();

					writer.writeClosingTag("alternate", true, true);
				}
				writer.writeArrayEnding("roundRobinAlternates");
			}

			if (numRanges > 1) {
				writer.writeClosingTag("sampleRange", true, true);
			}
		}

		if (numRanges > 1) {
			writer.writeArrayEnding("sampleRanges");
		}
		else if (numRanges == 0) {
			writer.writeOpeningTagEnd();
		}

		writer.writeClosingTag(tagName);
	}

	// Otherwise, if we're *not* a (multi)sample, here's the other option, which includes (multi)wavetable
	else {
		writer.writeAttribute("transpose", source->transpose);
		writer.writeAttribute("cents", source->cents);
		if (s == 1 && oscillatorSync) {
			writer.writeAttribute("oscillatorSync", oscillatorSync);
		}
		writer.writeAttribute("retrigPhase", oscRetriggerPhase[s]);

		// Sub-option for (multi)wavetable
		if (source->oscType == OscType::WAVETABLE && synth_mode::mayHaveResourceOscillators(synthMode)) {

			int32_t numRanges = source->ranges.getNumElements();

			if (numRanges > 1) {
				writer.writeOpeningTagEnd();
				writer.writeArrayStart("wavetableRanges");
			}

			for (int32_t e = 0; e < numRanges; e++) {
				MultisampleRange* range = (MultisampleRange*)source->ranges.getElement(e);

				if (numRanges > 1) {
					writer.writeOpeningTagBeginning("wavetableRange", true);

					if (e != numRanges - 1) {
						writer.writeAttribute("rangeTopNote", range->topNote);
					}
				}

				writer.writeAttribute("fileName", range->sampleHolder.audioFile
				                                      ? range->sampleHolder.audioFile->filePath.get()
				                                      : range->sampleHolder.filePath.get());

				if (numRanges > 1) {
					writer.closeTag(true);
				}
			}

			if (numRanges > 1) {
				writer.writeArrayEnding("wavetableRanges");
				writer.writeClosingTag(tagName);
			}
			else {
				goto justCloseTag;
			}
		}
		else if (source->oscType == OscType::DX7
		         && synth_mode::mayHaveResourceOscillators(
		             synthMode)) { // Don't combine this with the above "if" - there's an "else" below
			if (source->dxPatch) {
				DxPatch* patch = source->dxPatch;
				writer.writeAttributeHexBytes("dx7patch", patch->params, 156);

				if (patch->engineMode != 0) {
					writer.writeAttribute("dx7enginemode", patch->engineMode);
				}

				// real extension:
				if (patch->random_detune != 0) {
					writer.writeAttribute("dx7randomdetune", patch->random_detune);
				}
			}
			goto justCloseTag;
		}
		else {
justCloseTag:
			writer.closeTag();
		}
	}
}

bool Sound::readParamTagFromFile(Deserializer& reader, char const* tagName, ParamManagerForTimeline* paramManager,
                                 int32_t readAutomationUpToPos) {

	ParamCollectionSummary* unpatchedParamsSummary = paramManager->getUnpatchedParamSetSummary();
	UnpatchedParamSet* unpatchedParams = (UnpatchedParamSet*)unpatchedParamsSummary->paramCollection;
	ParamCollectionSummary* patchedParamsSummary = paramManager->getPatchedParamSetSummary();
	PatchedParamSet* patchedParams = (PatchedParamSet*)patchedParamsSummary->paramCollection;

	if (!strcmp(tagName, "portamento")) {
		unpatchedParams->readParam(reader, unpatchedParamsSummary, params::UNPATCHED_PORTAMENTO, readAutomationUpToPos);
		reader.exitTag("portamento");
	}
	else if (!strcmp(tagName, "compressorShape")) {
		unpatchedParams->readParam(reader, unpatchedParamsSummary, params::UNPATCHED_SIDECHAIN_SHAPE,
		                           readAutomationUpToPos);
		reader.exitTag("compressorShape");
	}

	else if (!strcmp(tagName, "noiseVolume")) {
		patchedParams->readParam(reader, patchedParamsSummary, params::LOCAL_NOISE_VOLUME, readAutomationUpToPos);
		reader.exitTag("noiseVolume");
	}
	else if (!strncmp(tagName, "keos", 4)) { // SynthMode::KEOS's params, dispatched from the shared tag/param table
		if (!readKeosParamTagFromFile(reader, tagName, patchedParams, patchedParamsSummary, readAutomationUpToPos)) {
			return false;
		}
	}
	else if (!strcmp(tagName, "oscAVolume")) {
		patchedParams->readParam(reader, patchedParamsSummary, params::LOCAL_OSC_A_VOLUME, readAutomationUpToPos);
		reader.exitTag("oscAVolume");
	}
	else if (!strcmp(tagName, "oscBVolume")) {
		patchedParams->readParam(reader, patchedParamsSummary, params::LOCAL_OSC_B_VOLUME, readAutomationUpToPos);
		reader.exitTag("oscBVolume");
	}
	else if (!strcmp(tagName, "oscAPulseWidth")) {
		patchedParams->readParam(reader, patchedParamsSummary, params::LOCAL_OSC_A_PHASE_WIDTH, readAutomationUpToPos);
		reader.exitTag("oscAPulseWidth");
	}
	else if (!strcmp(tagName, "oscBPulseWidth")) {
		patchedParams->readParam(reader, patchedParamsSummary, params::LOCAL_OSC_B_PHASE_WIDTH, readAutomationUpToPos);
		reader.exitTag("oscBPulseWidth");
	}
	else if (!strcmp(tagName, "oscAWavetablePosition")) {
		patchedParams->readParam(reader, patchedParamsSummary, params::LOCAL_OSC_A_WAVE_INDEX, readAutomationUpToPos);
		reader.exitTag();
	}
	else if (!strcmp(tagName, "oscBWavetablePosition")) {
		patchedParams->readParam(reader, patchedParamsSummary, params::LOCAL_OSC_B_WAVE_INDEX, readAutomationUpToPos);
		reader.exitTag();
	}
	else if (!strcmp(tagName, "volume")) {
		patchedParams->readParam(reader, patchedParamsSummary, params::GLOBAL_VOLUME_POST_FX, readAutomationUpToPos);
		reader.exitTag("volume");
	}
	else if (!strcmp(tagName, "pan")) {
		patchedParams->readParam(reader, patchedParamsSummary, params::LOCAL_PAN, readAutomationUpToPos);
		reader.exitTag("pan");
	}
	else if (!strcmp(tagName, "lpfFrequency")) {
		patchedParams->readParam(reader, patchedParamsSummary, params::LOCAL_LPF_FREQ, readAutomationUpToPos);
		reader.exitTag("lpfFrequency");
	}
	else if (!strcmp(tagName, "lpfResonance")) {
		patchedParams->readParam(reader, patchedParamsSummary, params::LOCAL_LPF_RESONANCE, readAutomationUpToPos);
		reader.exitTag("lpfResonance");
	}
	else if (!strcmp(tagName, "lpfMorph")) {
		patchedParams->readParam(reader, patchedParamsSummary, params::LOCAL_LPF_MORPH, readAutomationUpToPos);
		reader.exitTag("lpfMorph");
	}
	else if (!strcmp(tagName, "hpfFrequency")) {
		patchedParams->readParam(reader, patchedParamsSummary, params::LOCAL_HPF_FREQ, readAutomationUpToPos);
		reader.exitTag("hpfFrequency");
	}
	else if (!strcmp(tagName, "hpfResonance")) {
		patchedParams->readParam(reader, patchedParamsSummary, params::LOCAL_HPF_RESONANCE, readAutomationUpToPos);
		reader.exitTag("hpfResonance");
	}
	else if (!strcmp(tagName, "hpfMorph")) {
		patchedParams->readParam(reader, patchedParamsSummary, params::LOCAL_HPF_MORPH, readAutomationUpToPos);
		reader.exitTag("hpfMorph");
	}
	else if (!strcmp(tagName, "waveFold")) {
		patchedParams->readParam(reader, patchedParamsSummary, params::LOCAL_FOLD, readAutomationUpToPos);
		reader.exitTag("waveFold");
	}

	else if (!strcmp(tagName, "envelope1")) {
		reader.match('{');
		while (*(tagName = reader.readNextTagOrAttributeName())) {
			if (!strcmp(tagName, "attack")) {
				patchedParams->readParam(reader, patchedParamsSummary, params::LOCAL_ENV_0_ATTACK,
				                         readAutomationUpToPos);
				reader.exitTag("attack");
			}
			else if (!strcmp(tagName, "decay")) {
				patchedParams->readParam(reader, patchedParamsSummary, params::LOCAL_ENV_0_DECAY,
				                         readAutomationUpToPos);
				reader.exitTag("decay");
			}
			else if (!strcmp(tagName, "sustain")) {
				patchedParams->readParam(reader, patchedParamsSummary, params::LOCAL_ENV_0_SUSTAIN,
				                         readAutomationUpToPos);
				reader.exitTag("sustain");
			}
			else if (!strcmp(tagName, "release")) {
				patchedParams->readParam(reader, patchedParamsSummary, params::LOCAL_ENV_0_RELEASE,
				                         readAutomationUpToPos);
				reader.exitTag("release");
			}
		}
		reader.exitTag("envelope1", true);
	}
	else if (!strcmp(tagName, "envelope2")) {
		reader.match('{');
		while (*(tagName = reader.readNextTagOrAttributeName())) {
			if (!strcmp(tagName, "attack")) {
				patchedParams->readParam(reader, patchedParamsSummary, params::LOCAL_ENV_1_ATTACK,
				                         readAutomationUpToPos);
				reader.exitTag("attack");
			}
			else if (!strcmp(tagName, "decay")) {
				patchedParams->readParam(reader, patchedParamsSummary, params::LOCAL_ENV_1_DECAY,
				                         readAutomationUpToPos);
				reader.exitTag("decay");
			}
			else if (!strcmp(tagName, "sustain")) {
				patchedParams->readParam(reader, patchedParamsSummary, params::LOCAL_ENV_1_SUSTAIN,
				                         readAutomationUpToPos);
				reader.exitTag("sustain");
			}
			else if (!strcmp(tagName, "release")) {
				patchedParams->readParam(reader, patchedParamsSummary, params::LOCAL_ENV_1_RELEASE,
				                         readAutomationUpToPos);
				reader.exitTag("release");
			}
		}
		reader.exitTag("envelope2", true);
	}
	else if (!strcmp(tagName, "envelope3")) {
		reader.match('{');
		while (*(tagName = reader.readNextTagOrAttributeName())) {
			if (!strcmp(tagName, "attack")) {
				patchedParams->readParam(reader, patchedParamsSummary, params::LOCAL_ENV_2_ATTACK,
				                         readAutomationUpToPos);
				reader.exitTag("attack");
			}
			else if (!strcmp(tagName, "decay")) {
				patchedParams->readParam(reader, patchedParamsSummary, params::LOCAL_ENV_2_DECAY,
				                         readAutomationUpToPos);
				reader.exitTag("decay");
			}
			else if (!strcmp(tagName, "sustain")) {
				patchedParams->readParam(reader, patchedParamsSummary, params::LOCAL_ENV_2_SUSTAIN,
				                         readAutomationUpToPos);
				reader.exitTag("sustain");
			}
			else if (!strcmp(tagName, "release")) {
				patchedParams->readParam(reader, patchedParamsSummary, params::LOCAL_ENV_2_RELEASE,
				                         readAutomationUpToPos);
				reader.exitTag("release");
			}
		}
		reader.exitTag("envelope3", true);
	}
	else if (!strcmp(tagName, "envelope4")) {
		reader.match('{');
		while (*(tagName = reader.readNextTagOrAttributeName())) {
			if (!strcmp(tagName, "attack")) {
				patchedParams->readParam(reader, patchedParamsSummary, params::LOCAL_ENV_3_ATTACK,
				                         readAutomationUpToPos);
				reader.exitTag("attack");
			}
			else if (!strcmp(tagName, "decay")) {
				patchedParams->readParam(reader, patchedParamsSummary, params::LOCAL_ENV_3_DECAY,
				                         readAutomationUpToPos);
				reader.exitTag("decay");
			}
			else if (!strcmp(tagName, "sustain")) {
				patchedParams->readParam(reader, patchedParamsSummary, params::LOCAL_ENV_3_SUSTAIN,
				                         readAutomationUpToPos);
				reader.exitTag("sustain");
			}
			else if (!strcmp(tagName, "release")) {
				patchedParams->readParam(reader, patchedParamsSummary, params::LOCAL_ENV_3_RELEASE,
				                         readAutomationUpToPos);
				reader.exitTag("release");
			}
		}
		reader.exitTag("envelope4", true);
	}
	else if (!strcmp(tagName, "lfo1Rate")) {
		patchedParams->readParam(reader, patchedParamsSummary, params::GLOBAL_LFO_FREQ_1, readAutomationUpToPos);
		reader.exitTag("lfo1Rate");
	}
	else if (!strcmp(tagName, "lfo2Rate")) {
		patchedParams->readParam(reader, patchedParamsSummary, params::LOCAL_LFO_LOCAL_FREQ_1, readAutomationUpToPos);
		reader.exitTag("lfo2Rate");
	}
	else if (!strcmp(tagName, "lfo3Rate")) {
		patchedParams->readParam(reader, patchedParamsSummary, params::GLOBAL_LFO_FREQ_2, readAutomationUpToPos);
		reader.exitTag("lfo3Rate");
	}
	else if (!strcmp(tagName, "lfo4Rate")) {
		patchedParams->readParam(reader, patchedParamsSummary, params::LOCAL_LFO_LOCAL_FREQ_2, readAutomationUpToPos);
		reader.exitTag("lfo4Rate");
	}
	else if (!strcmp(tagName, "modulator1Amount")) {
		patchedParams->readParam(reader, patchedParamsSummary, params::LOCAL_MODULATOR_0_VOLUME, readAutomationUpToPos);
		reader.exitTag("modulator1Amount");
	}
	else if (!strcmp(tagName, "modulator2Amount")) {
		patchedParams->readParam(reader, patchedParamsSummary, params::LOCAL_MODULATOR_1_VOLUME, readAutomationUpToPos);
		reader.exitTag("modulator2Amount");
	}
	else if (!strcmp(tagName, "modulator1Feedback")) {
		patchedParams->readParam(reader, patchedParamsSummary, params::LOCAL_MODULATOR_0_FEEDBACK,
		                         readAutomationUpToPos);
		reader.exitTag("modulator1Feedback");
	}
	else if (!strcmp(tagName, "modulator2Feedback")) {
		patchedParams->readParam(reader, patchedParamsSummary, params::LOCAL_MODULATOR_1_FEEDBACK,
		                         readAutomationUpToPos);
		reader.exitTag("modulator2Feedback");
	}
	else if (!strcmp(tagName, "modulator1PulseWidth")) {
		patchedParams->readParam(reader, patchedParamsSummary, params::LOCAL_MODULATOR_0_PHASE_WIDTH,
		                         readAutomationUpToPos);
		reader.exitTag("modulator1PulseWidth");
	}
	else if (!strcmp(tagName, "modulator2PulseWidth")) {
		patchedParams->readParam(reader, patchedParamsSummary, params::LOCAL_MODULATOR_1_PHASE_WIDTH,
		                         readAutomationUpToPos);
		reader.exitTag("modulator2PulseWidth");
	}
	else if (!strcmp(tagName, "carrier1Feedback")) {
		patchedParams->readParam(reader, patchedParamsSummary, params::LOCAL_CARRIER_0_FEEDBACK, readAutomationUpToPos);
		reader.exitTag("carrier1Feedback");
	}
	else if (!strcmp(tagName, "carrier2Feedback")) {
		patchedParams->readParam(reader, patchedParamsSummary, params::LOCAL_CARRIER_1_FEEDBACK, readAutomationUpToPos);
		reader.exitTag("carrier2Feedback");
	}
	else if (!strcmp(tagName, "pitchAdjust")) {
		patchedParams->readParam(reader, patchedParamsSummary, params::LOCAL_PITCH_ADJUST, readAutomationUpToPos);
		reader.exitTag("pitchAdjust");
	}
	else if (!strcmp(tagName, "oscAPitchAdjust")) {
		patchedParams->readParam(reader, patchedParamsSummary, params::LOCAL_OSC_A_PITCH_ADJUST, readAutomationUpToPos);
		reader.exitTag("oscAPitchAdjust");
	}
	else if (!strcmp(tagName, "oscBPitchAdjust")) {
		patchedParams->readParam(reader, patchedParamsSummary, params::LOCAL_OSC_B_PITCH_ADJUST, readAutomationUpToPos);
		reader.exitTag("oscBPitchAdjust");
	}
	else if (!strcmp(tagName, "mod1PitchAdjust")) {
		patchedParams->readParam(reader, patchedParamsSummary, params::LOCAL_MODULATOR_0_PITCH_ADJUST,
		                         readAutomationUpToPos);
		reader.exitTag("mod1PitchAdjust");
	}
	else if (!strcmp(tagName, "mod2PitchAdjust")) {
		patchedParams->readParam(reader, patchedParamsSummary, params::LOCAL_MODULATOR_1_PITCH_ADJUST,
		                         readAutomationUpToPos);
		reader.exitTag("mod2PitchAdjust");
	}
	else if (!strcmp(tagName, "modFXRate")) {
		patchedParams->readParam(reader, patchedParamsSummary, params::GLOBAL_MOD_FX_RATE, readAutomationUpToPos);
		reader.exitTag("modFXRate");
	}
	else if (!strcmp(tagName, "modFXDepth")) {
		patchedParams->readParam(reader, patchedParamsSummary, params::GLOBAL_MOD_FX_DEPTH, readAutomationUpToPos);
		reader.exitTag("modFXDepth");
	}
	else if (!strcmp(tagName, "delayRate")) {
		patchedParams->readParam(reader, patchedParamsSummary, params::GLOBAL_DELAY_RATE, readAutomationUpToPos);
		reader.exitTag("delayRate");
	}
	else if (!strcmp(tagName, "delayFeedback")) {
		patchedParams->readParam(reader, patchedParamsSummary, params::GLOBAL_DELAY_FEEDBACK, readAutomationUpToPos);
		reader.exitTag("delayFeedback");
	}
	else if (!strcmp(tagName, "reverbAmount")) {
		patchedParams->readParam(reader, patchedParamsSummary, params::GLOBAL_REVERB_AMOUNT, readAutomationUpToPos);
		reader.exitTag("reverbAmount");
	}
	else if (!strcmp(tagName, "arpeggiatorRate")) {
		patchedParams->readParam(reader, patchedParamsSummary, params::GLOBAL_ARP_RATE, readAutomationUpToPos);
		reader.exitTag("arpeggiatorRate");
	}
	else if (!strcmp(tagName, "patchCables")) {
		paramManager->getPatchCableSet()->readPatchCablesFromFile(reader, readAutomationUpToPos);
		reader.exitTag("patchCables");
	}
	else if (ModControllableAudio::readParamTagFromFile(reader, tagName, paramManager, readAutomationUpToPos)) {}

	else {
		return false;
	}

	return true;
}

void Sound::writeParamsToFile(Serializer& writer, ParamManager* paramManager, bool writeAutomation) {
	// A song holds the parameters in the tags ModControllableAudio::writeParamTagsToFile() writes.
	if (writeAutomation) {
		writer.writeOpeningTagEnd();
		paramManager->getPatchCableSet()->writePatchCablesToFile(writer, true);
		ModControllableAudio::writeParamTagsToFile(writer, paramManager, true);
		return;
	}

	PatchedParamSet* patchedParams = paramManager->getPatchedParamSet();
	UnpatchedParamSet* unpatchedParams = paramManager->getUnpatchedParamSet();

	unpatchedParams->writeParamAsAttribute(writer, "portamento", params::UNPATCHED_PORTAMENTO, writeAutomation);
	unpatchedParams->writeParamAsAttribute(writer, "compressorShape", params::UNPATCHED_SIDECHAIN_SHAPE,
	                                       writeAutomation);

	patchedParams->writeParamAsAttribute(writer, "oscAVolume", params::LOCAL_OSC_A_VOLUME, writeAutomation);
	patchedParams->writeParamAsAttribute(writer, "oscAPulseWidth", params::LOCAL_OSC_A_PHASE_WIDTH, writeAutomation);
	patchedParams->writeParamAsAttribute(writer, "oscAWavetablePosition", params::LOCAL_OSC_A_WAVE_INDEX,
	                                     writeAutomation);
	patchedParams->writeParamAsAttribute(writer, "oscBVolume", params::LOCAL_OSC_B_VOLUME, writeAutomation);
	patchedParams->writeParamAsAttribute(writer, "oscBPulseWidth", params::LOCAL_OSC_B_PHASE_WIDTH, writeAutomation);
	patchedParams->writeParamAsAttribute(writer, "oscBWavetablePosition", params::LOCAL_OSC_B_WAVE_INDEX,
	                                     writeAutomation);
	patchedParams->writeParamAsAttribute(writer, "noiseVolume", params::LOCAL_NOISE_VOLUME, writeAutomation);

	patchedParams->writeParamAsAttribute(writer, "volume", params::GLOBAL_VOLUME_POST_FX, writeAutomation);
	patchedParams->writeParamAsAttribute(writer, "pan", params::LOCAL_PAN, writeAutomation);

	patchedParams->writeParamAsAttribute(writer, "lpfFrequency", params::LOCAL_LPF_FREQ, writeAutomation);
	patchedParams->writeParamAsAttribute(writer, "lpfResonance", params::LOCAL_LPF_RESONANCE, writeAutomation);

	patchedParams->writeParamAsAttribute(writer, "hpfFrequency", params::LOCAL_HPF_FREQ, writeAutomation);
	patchedParams->writeParamAsAttribute(writer, "hpfResonance", params::LOCAL_HPF_RESONANCE, writeAutomation);

	patchedParams->writeParamAsAttribute(writer, "lfo1Rate", params::GLOBAL_LFO_FREQ_1, writeAutomation);
	patchedParams->writeParamAsAttribute(writer, "lfo2Rate", params::LOCAL_LFO_LOCAL_FREQ_1, writeAutomation);
	patchedParams->writeParamAsAttribute(writer, "lfo3Rate", params::GLOBAL_LFO_FREQ_2, writeAutomation);
	patchedParams->writeParamAsAttribute(writer, "lfo4Rate", params::LOCAL_LFO_LOCAL_FREQ_2, writeAutomation);

	patchedParams->writeParamAsAttribute(writer, "modulator1Amount", params::LOCAL_MODULATOR_0_VOLUME, writeAutomation);
	patchedParams->writeParamAsAttribute(writer, "modulator1Feedback", params::LOCAL_MODULATOR_0_FEEDBACK,
	                                     writeAutomation);
	patchedParams->writeParamAsAttribute(writer, "modulator2Amount", params::LOCAL_MODULATOR_1_VOLUME, writeAutomation);
	patchedParams->writeParamAsAttribute(writer, "modulator2Feedback", params::LOCAL_MODULATOR_1_FEEDBACK,
	                                     writeAutomation);
	patchedParams->writeParamAsAttribute(writer, "modulator1PulseWidth", params::LOCAL_MODULATOR_0_PHASE_WIDTH,
	                                     writeAutomation);
	patchedParams->writeParamAsAttribute(writer, "modulator2PulseWidth", params::LOCAL_MODULATOR_1_PHASE_WIDTH,
	                                     writeAutomation);

	patchedParams->writeParamAsAttribute(writer, "carrier1Feedback", params::LOCAL_CARRIER_0_FEEDBACK, writeAutomation);
	patchedParams->writeParamAsAttribute(writer, "carrier2Feedback", params::LOCAL_CARRIER_1_FEEDBACK, writeAutomation);

	patchedParams->writeParamAsAttribute(writer, "pitchAdjust", params::LOCAL_PITCH_ADJUST, writeAutomation, true);
	patchedParams->writeParamAsAttribute(writer, "oscAPitchAdjust", params::LOCAL_OSC_A_PITCH_ADJUST, writeAutomation,
	                                     true);
	patchedParams->writeParamAsAttribute(writer, "oscBPitchAdjust", params::LOCAL_OSC_B_PITCH_ADJUST, writeAutomation,
	                                     true);
	patchedParams->writeParamAsAttribute(writer, "mod1PitchAdjust", params::LOCAL_MODULATOR_0_PITCH_ADJUST,
	                                     writeAutomation, true);
	patchedParams->writeParamAsAttribute(writer, "mod2PitchAdjust", params::LOCAL_MODULATOR_1_PITCH_ADJUST,
	                                     writeAutomation, true);

	patchedParams->writeParamAsAttribute(writer, "modFXRate", params::GLOBAL_MOD_FX_RATE, writeAutomation);
	patchedParams->writeParamAsAttribute(writer, "modFXDepth", params::GLOBAL_MOD_FX_DEPTH, writeAutomation);

	patchedParams->writeParamAsAttribute(writer, "delayRate", params::GLOBAL_DELAY_RATE, writeAutomation);
	patchedParams->writeParamAsAttribute(writer, "delayFeedback", params::GLOBAL_DELAY_FEEDBACK, writeAutomation);

	patchedParams->writeParamAsAttribute(writer, "reverbAmount", params::GLOBAL_REVERB_AMOUNT, writeAutomation);

	patchedParams->writeParamAsAttribute(writer, "arpeggiatorRate", params::GLOBAL_ARP_RATE, writeAutomation);

	ModControllableAudio::writeParamAttributesToFile(writer, paramManager, writeAutomation);

	// Community Firmware parameters (always write them after the official ones, just before closing the parent tag)

	patchedParams->writeParamAsAttribute(writer, "lpfMorph", params::LOCAL_LPF_MORPH, writeAutomation);
	patchedParams->writeParamAsAttribute(writer, "hpfMorph", params::LOCAL_HPF_MORPH, writeAutomation);

	patchedParams->writeParamAsAttribute(writer, "waveFold", params::LOCAL_FOLD, writeAutomation);

	// SynthMode::KEOS's params (src/dsp/keos), written from the same tag/param table the read sites dispatch on
	for (auto& kp : kKeosTagParams) {
		patchedParams->writeParamAsAttribute(writer, kp.tag, kp.param, writeAutomation);
	}

	writer.writeOpeningTagEnd();

	// Envelopes
	writer.writeOpeningTagBeginning("envelope1");
	patchedParams->writeParamAsAttribute(writer, "attack", params::LOCAL_ENV_0_ATTACK, writeAutomation);
	patchedParams->writeParamAsAttribute(writer, "decay", params::LOCAL_ENV_0_DECAY, writeAutomation);
	patchedParams->writeParamAsAttribute(writer, "sustain", params::LOCAL_ENV_0_SUSTAIN, writeAutomation);
	patchedParams->writeParamAsAttribute(writer, "release", params::LOCAL_ENV_0_RELEASE, writeAutomation);
	writer.closeTag();

	writer.writeOpeningTagBeginning("envelope2");
	patchedParams->writeParamAsAttribute(writer, "attack", params::LOCAL_ENV_1_ATTACK, writeAutomation);
	patchedParams->writeParamAsAttribute(writer, "decay", params::LOCAL_ENV_1_DECAY, writeAutomation);
	patchedParams->writeParamAsAttribute(writer, "sustain", params::LOCAL_ENV_1_SUSTAIN, writeAutomation);
	patchedParams->writeParamAsAttribute(writer, "release", params::LOCAL_ENV_1_RELEASE, writeAutomation);
	writer.closeTag();

	writer.writeOpeningTagBeginning("envelope3");
	patchedParams->writeParamAsAttribute(writer, "attack", params::LOCAL_ENV_2_ATTACK, writeAutomation);
	patchedParams->writeParamAsAttribute(writer, "decay", params::LOCAL_ENV_2_DECAY, writeAutomation);
	patchedParams->writeParamAsAttribute(writer, "sustain", params::LOCAL_ENV_2_SUSTAIN, writeAutomation);
	patchedParams->writeParamAsAttribute(writer, "release", params::LOCAL_ENV_2_RELEASE, writeAutomation);
	writer.closeTag();

	writer.writeOpeningTagBeginning("envelope4");
	patchedParams->writeParamAsAttribute(writer, "attack", params::LOCAL_ENV_3_ATTACK, writeAutomation);
	patchedParams->writeParamAsAttribute(writer, "decay", params::LOCAL_ENV_3_DECAY, writeAutomation);
	patchedParams->writeParamAsAttribute(writer, "sustain", params::LOCAL_ENV_3_SUSTAIN, writeAutomation);
	patchedParams->writeParamAsAttribute(writer, "release", params::LOCAL_ENV_3_RELEASE, writeAutomation);
	writer.closeTag();

	paramManager->getPatchCableSet()->writePatchCablesToFile(writer, writeAutomation);

	ModControllableAudio::writeParamTagsToFile(writer, paramManager, writeAutomation);
}

void Sound::writeToFile(Serializer& writer, bool savingSong, ParamManager* paramManager,
                        ArpeggiatorSettings* arpSettings, const char* pathAttribute) {

	writer.writeAttribute("polyphonic", polyphonyModeToString(polyphonic));
	writer.writeAttribute("voicePriority", util::to_underlying(voicePriority));

	// Send level
	if (sideChainSendLevel != 0) {
		writer.writeAttribute("sideChainSend", sideChainSendLevel);
	}

	writer.writeAttribute("mode", (char*)synthModeToString(synthMode));

	if (transpose != 0) {
		writer.writeAttribute("transpose", transpose);
	}
	if (cents != 0) {
		writer.writeAttribute("cents", cents);
	}

	ModControllableAudio::writeAttributesToFile(writer);

	// Community Firmware parameters (always write them after the official ones)
	if (pathAttribute) {
		writer.writeAttribute("path", pathAttribute);
	}
	writer.writeAttribute("maxVoices", maxVoiceCount);

	writer.writeOpeningTagEnd();

	writeSourceToFile(writer, 0, "osc1");
	writeSourceToFile(writer, 1, "osc2");

	// LFOs
	writer.writeOpeningTagBeginning("lfo1");
	writer.writeAttribute("type", lfoTypeToString(lfoConfig[LFO1_ID].waveType), false);
	writer.writeAbsoluteSyncLevelToFile(currentSong, "syncLevel", lfoConfig[LFO1_ID].syncLevel, false);
	// Community Firmware parameters (always write them after the official ones, just before closing the parent tag)
	writer.writeSyncTypeToFile(currentSong, "syncType", lfoConfig[LFO1_ID].syncType, false);
	writeWarbleVersion(writer, LFO1_ID);
	writer.closeTag();

	writer.writeOpeningTagBeginning("lfo2");
	writer.writeAttribute("type", lfoTypeToString(lfoConfig[LFO2_ID].waveType), false);
	// Community Firmware parameters
	writer.writeAbsoluteSyncLevelToFile(currentSong, "syncLevel", lfoConfig[LFO2_ID].syncLevel, false);
	writer.writeSyncTypeToFile(currentSong, "syncType", lfoConfig[LFO2_ID].syncType, false);
	writeWarbleVersion(writer, LFO2_ID);
	writer.closeTag();

	writer.writeOpeningTagBeginning("lfo3");
	writer.writeAttribute("type", lfoTypeToString(lfoConfig[LFO3_ID].waveType), false);
	writer.writeAbsoluteSyncLevelToFile(currentSong, "syncLevel", lfoConfig[LFO3_ID].syncLevel, false);
	// Community Firmware parameters (always write them after the official ones, just before closing the parent tag)
	writer.writeSyncTypeToFile(currentSong, "syncType", lfoConfig[LFO3_ID].syncType, false);
	writeWarbleVersion(writer, LFO3_ID);
	writer.closeTag();

	writer.writeOpeningTagBeginning("lfo4");
	writer.writeAttribute("type", lfoTypeToString(lfoConfig[LFO4_ID].waveType), false);
	// Community Firmware parameters
	writer.writeAbsoluteSyncLevelToFile(currentSong, "syncLevel", lfoConfig[LFO4_ID].syncLevel, false);
	writer.writeSyncTypeToFile(currentSong, "syncType", lfoConfig[LFO4_ID].syncType, false);
	writeWarbleVersion(writer, LFO4_ID);
	writer.closeTag();

	// Community Firmware: envelope modes and curves, only when they're not the classic ADSR
	for (int32_t e = 0; e < kNumEnvelopes; e++) {
		const auto& config = envelopeConfig[e];
		if (config.isDefault()) {
			continue;
		}
		writer.writeOpeningTagBeginning(kEnvelopeSettingsTags[e]);
		writer.writeAttribute("mode", deluge::modulation::envelopeModeToString(config.mode), false);
		writer.writeAttribute("curve", static_cast<int32_t>(config.curve), false);
		if (config.follow != deluge::modulation::EnvelopeFollow::Z) {
			writer.writeAttribute("follow", deluge::modulation::envelopeFollowToString(config.follow), false);
		}
		writer.closeTag();
	}

	if (synth_mode::hasModulators(synthMode)) {

		writer.writeOpeningTagBeginning("modulator1");
		writer.writeAttribute("transpose", modulatorTranspose[0]);
		writer.writeAttribute("cents", modulatorCents[0]);
		writer.writeAttribute("retrigPhase", modulatorRetriggerPhase[0]);
		if (synth_mode::hasPairedSources(synthMode)) {
			writer.writeAttribute("warp", warpTypeToString(analogWarpTypes[0]));
			writer.writeAttribute("ratio",
			                      warpRatioHundredths(analogWarpRatios[0], modulatorTranspose[0], modulatorCents[0]));
			writer.writeAttribute("detune", analogWarpDetunes[0]);
		}
		writer.closeTag();

		writer.writeOpeningTagBeginning("modulator2");
		writer.writeAttribute("transpose", modulatorTranspose[1]);
		writer.writeAttribute("cents", modulatorCents[1]);
		writer.writeAttribute("retrigPhase", modulatorRetriggerPhase[1]);
		writer.writeAttribute("toModulator1", modulator1ToModulator0);
		if (synth_mode::hasPairedSources(synthMode)) {
			writer.writeAttribute("warp", warpTypeToString(analogWarpTypes[1]));
			writer.writeAttribute("ratio",
			                      warpRatioHundredths(analogWarpRatios[1], modulatorTranspose[1], modulatorCents[1]));
			writer.writeAttribute("detune", analogWarpDetunes[1]);
		}
		if (synth_mode::usesPhysicalModels(synthMode)) {
			writer.writeAttribute("routing", physicalRoutingToString(physicalRouting));
		}
		writer.closeTag();
	}

	writer.writeOpeningTagBeginning("unison");
	writer.writeAttribute("num", numUnison, false);
	writer.writeAttribute("detune", unisonDetune, false);
	// Community Firmware parameters (always write them after the official ones, just before closing the parent tag)
	writer.writeAttribute("spread", unisonStereoSpread, false);
	writer.closeTag();

	if (paramManager) {
		writer.writeOpeningTagBeginning("defaultParams", true);
		Sound::writeParamsToFile(writer, paramManager, false);
		writer.writeClosingTag("defaultParams", true, true);
	}

	if (arpSettings != nullptr) {
		writer.writeOpeningTagBeginning("arpeggiator");
		arpSettings->writeCommonParamsToFile(writer, currentSong);
		writer.closeTag();
	}

	// Mod knobs
	writer.writeArrayStart("modKnobs");
	for (int32_t k = 0; k < kNumModButtons; k++) {
		for (int32_t w = 0; w < kNumPhysicalModKnobs; w++) {
			ModKnob* knob = &modKnobs[k][w];
			writer.writeOpeningTagBeginning("modKnob", true);
			writer.writeAttribute(
			    "controlsParam",
			    params::paramNameForFile(params::Kind::UNPATCHED_SOUND, knob->paramDescriptor.getJustTheParam()),
			    false);
			if (!knob->paramDescriptor.isJustAParam()) {
				writer.writeAttribute("patchAmountFromSource",
				                      sourceToString(knob->paramDescriptor.getTopLevelSource()), false);

				if (knob->paramDescriptor.hasSecondSource()) {
					writer.writeAttribute("patchAmountFromSecondSource",
					                      sourceToString(knob->paramDescriptor.getSecondSourceFromTop()));
				}
			}
			writer.closeTag(true);
		}
	}
	writer.writeArrayEnding("modKnobs");

	// Output MIDI note for Drums
	writer.writeOpeningTagBeginning("midiOutput");
	writer.writeAttribute("channel", outputMidiChannel);
	writer.writeAttribute("noteForDrum", outputMidiNoteForDrum);
	writer.closeTag();

	ModControllableAudio::writeTagsToFile(writer, savingSong);
}

int16_t Sound::getMaxOscTranspose(InstrumentClip* clip) {

	int32_t maxRawOscTranspose = -32768;
	for (int32_t s = 0; s < kNumSources; s++) {
		if (!synth_mode::mayHaveResourceOscillators(synthMode) || sources[s].oscType != OscType::SAMPLE) {
			maxRawOscTranspose = std::max<int32_t>(maxRawOscTranspose, sources[s].transpose);
		}
	}

	if (synth_mode::hasModulators(synthMode)) {
		maxRawOscTranspose = std::max(maxRawOscTranspose, (int32_t)modulatorTranspose[0]);
		maxRawOscTranspose = std::max(maxRawOscTranspose, (int32_t)modulatorTranspose[1]);
	}

	if (maxRawOscTranspose == -32768) {
		maxRawOscTranspose = 0;
	}

	ArpeggiatorSettings* arpSettings = getArpSettings(clip);

	if (arpSettings != nullptr && arpSettings->mode != ArpMode::OFF) {
		maxRawOscTranspose += (arpSettings->numOctaves - 1) * 12;
	}

	return maxRawOscTranspose + transpose;
}

int16_t Sound::getMinOscTranspose() {

	int32_t minRawOscTranspose = 32767;
	for (int32_t s = 0; s < kNumSources; s++) {
		if (!synth_mode::mayHaveResourceOscillators(synthMode) || sources[s].oscType != OscType::SAMPLE) {
			minRawOscTranspose = std::min<int32_t>(minRawOscTranspose, sources[s].transpose);
		}
	}

	if (synth_mode::hasModulators(synthMode)) {
		minRawOscTranspose = std::min(minRawOscTranspose, (int32_t)modulatorTranspose[0]);
		minRawOscTranspose = std::min(minRawOscTranspose, (int32_t)modulatorTranspose[1]);
	}

	if (minRawOscTranspose == 32767) {
		minRawOscTranspose = 0;
	}

	return minRawOscTranspose + transpose;
}

// Returns true if more loading needed later
Error Sound::loadAllAudioFiles(bool mayActuallyReadFiles) {

	for (int32_t s = 0; s < kNumSources; s++) {
		if (sources[s].oscType == OscType::SAMPLE || sources[s].oscType == OscType::WAVETABLE) {
			Error error = sources[s].loadAllSamples(mayActuallyReadFiles);
			if (error != Error::NONE) {
				return error;
			}
		}
	}

	return Error::NONE;
}

bool Sound::envelopeHasSustainCurrently(int32_t e, ParamManagerForTimeline* paramManager,
                                        const deluge::note_locks::LockSet* locks) {
	switch (envelopeConfig[e].mode) {
	case deluge::modulation::EnvelopeMode::AHD:
		return false; // one-shot
	case deluge::modulation::EnvelopeMode::AR:
	case deluge::modulation::EnvelopeMode::MPE:
		return true; // holds while the note does
	default:
		break;
	}

	auto value = [&](int32_t p) {
		std::optional<int32_t> locked = locks != nullptr ? locks->get(p) : std::nullopt;
		return locked.value_or(paramManager->getPatchedValueForRender(p));
	};

	// These params are fetched "pre-LPF". A unipolar cable to sustain can lift it off 0 whatever the knob says.
	return (value(params::LOCAL_ENV_0_SUSTAIN + e) != -2147483648
	        || value(params::LOCAL_ENV_0_DECAY + e) > value(params::LOCAL_ENV_0_RELEASE + e)
	        || paramManager->getPatchCableSet()->hasAdditiveUnipolarCableTo(params::LOCAL_ENV_0_SUSTAIN + e));
}

bool Sound::envelopeHasSustainEver(int32_t e, ParamManagerForTimeline* paramManager,
                                   const deluge::note_locks::LockSet* locks) {
	switch (envelopeConfig[e].mode) {
	case deluge::modulation::EnvelopeMode::AHD:
		return false;
	case deluge::modulation::EnvelopeMode::AR:
	case deluge::modulation::EnvelopeMode::MPE:
		return true;
	default:
		break;
	}

	PatchedParamSet* patchedParams = paramManager->getPatchedParamSet();

	// A lock replaces the knob value and its automation for the whole note
	auto lock = [&](int32_t p) { return locks != nullptr ? locks->get(p) : std::nullopt; };
	std::optional<int32_t> sustainLock = lock(params::LOCAL_ENV_0_SUSTAIN + e);
	std::optional<int32_t> decayLock = lock(params::LOCAL_ENV_0_DECAY + e);
	std::optional<int32_t> releaseLock = lock(params::LOCAL_ENV_0_RELEASE + e);

	return (sustainLock ? *sustainLock != -2147483648
	                    : patchedParams->params[params::LOCAL_ENV_0_SUSTAIN + e].containsSomething(-2147483648))
	       || paramManager->getPatchCableSet()->hasAdditiveUnipolarCableTo(params::LOCAL_ENV_0_SUSTAIN + e)
	       || (!decayLock && patchedParams->params[params::LOCAL_ENV_0_DECAY + e].isAutomated())
	       || (!releaseLock && patchedParams->params[params::LOCAL_ENV_0_RELEASE + e].isAutomated())
	       || (decayLock ? *decayLock : paramManager->getPatchedValueForRender(params::LOCAL_ENV_0_DECAY + e))
	              > (releaseLock ? *releaseLock
	                             : paramManager->getPatchedValueForRender(params::LOCAL_ENV_0_RELEASE + e));
}

void Sound::modButtonAction(uint8_t whichModButton, bool on, ParamManagerForTimeline* paramManager) {
	endStutter(paramManager);

	int32_t modKnobMode = *getModKnobMode();

	ModKnob* ourModKnobTop = &modKnobs[modKnobMode][1];
	ModKnob* ourModKnobBottom = &modKnobs[modKnobMode][0];

	// mod button popup logic
	// if top knob == LPF Freq && bottom knob == LPF Reso
	// if top knob == HPF Freq && bottom knob == HPF Reso
	// if top knob == Treble && bottom knob == Bass
	// --> displayFilterSettings(on, currentFilterType);

	// if top knob == Delay Rate && bottom knob == Delay Amount
	// --> displayDelaySettings(on);

	// if top knob == Sidechain && bottom knob == Reverb Amount
	// --> displaySidechainAndReverbSettings(on);

	// else --> display param name

	if (ourModKnobTop->paramDescriptor.isSetToParamWithNoSource(params::LOCAL_LPF_FREQ)
	    && ourModKnobBottom->paramDescriptor.isSetToParamWithNoSource(params::LOCAL_LPF_RESONANCE)) {
		displayFilterSettings(on, FilterType::LPF);
	}
	else if (ourModKnobTop->paramDescriptor.isSetToParamWithNoSource(params::LOCAL_HPF_FREQ)
	         && ourModKnobBottom->paramDescriptor.isSetToParamWithNoSource(params::LOCAL_HPF_RESONANCE)) {
		displayFilterSettings(on, FilterType::HPF);
	}
	else if (ourModKnobTop->paramDescriptor.isSetToParamWithNoSource(params::UNPATCHED_START + params::UNPATCHED_TREBLE)
	         && ourModKnobBottom->paramDescriptor.isSetToParamWithNoSource(params::UNPATCHED_START
	                                                                       + params::UNPATCHED_BASS)) {
		displayFilterSettings(on, FilterType::EQ);
	}
	else if (ourModKnobTop->paramDescriptor.isSetToParamWithNoSource(params::GLOBAL_DELAY_RATE)
	         && ourModKnobBottom->paramDescriptor.isSetToParamWithNoSource(params::GLOBAL_DELAY_FEEDBACK)) {
		displayDelaySettings(on);
	}
	else if ((ourModKnobTop->paramDescriptor.hasJustOneSource()
	          && ourModKnobTop->paramDescriptor.getTopLevelSource() == PatchSource::SIDECHAIN)
	         && ourModKnobBottom->paramDescriptor.isSetToParamWithNoSource(params::GLOBAL_REVERB_AMOUNT)) {
		displaySidechainAndReverbSettings(on);
	}
	else {
		displayOtherModKnobSettings(whichModButton, on);
	}
}

ModelStackWithAutoParam* Sound::getParamFromModEncoder(int32_t whichModEncoder,
                                                       ModelStackWithThreeMainThings* modelStack, bool allowCreation) {

	// If setting up a macro by holding its encoder down, the knobs will represent macro control-amounts rather than
	// actual "params", so there's no "param".
	if (isUIModeActive(UI_MODE_MACRO_SETTING_UP)) {
		return modelStack->addParam(nullptr, nullptr, 0, nullptr); // "none"
	}
	return getParamFromModEncoderDeeper(whichModEncoder, modelStack, allowCreation);
}

ModelStackWithAutoParam* Sound::getParamFromModEncoderDeeper(int32_t whichModEncoder,
                                                             ModelStackWithThreeMainThings* modelStack,
                                                             bool allowCreation) {

	int32_t paramId;
	ParamCollectionSummary* summary;

	ParamManagerForTimeline* paramManager = (ParamManagerForTimeline*)modelStack->paramManager;

	int32_t modKnobMode = *getModKnobMode();
	ModKnob* knob = &modKnobs[modKnobMode][whichModEncoder];

	if (knob->paramDescriptor.isJustAParam()) {
		int32_t p = knob->paramDescriptor.getJustTheParam();

		// Unpatched param
		if (p >= params::UNPATCHED_START) {
			paramId = p - params::UNPATCHED_START;
			summary = paramManager->getUnpatchedParamSetSummary();
		}

		// Patched param
		else {
			paramId = p;
			summary = paramManager->getPatchedParamSetSummary();
		}
	}

	// Patch cable
	else {
		paramId = knob->paramDescriptor.data;
		summary = paramManager->getPatchCableSetSummary();
	}

	ModelStackWithParamId* newModelStack1 =
	    modelStack->addParamCollectionAndId(summary->paramCollection, summary, paramId);
	return newModelStack1->paramCollection->getAutoParamFromId(newModelStack1, allowCreation);
}

bool Sound::modEncoderButtonAction(uint8_t whichModEncoder, bool on, ModelStackWithThreeMainThings* modelStack) {

	int32_t modKnobMode = *getModKnobMode();

	ModKnob* ourModKnob = &modKnobs[modKnobMode][whichModEncoder];

	if (ourModKnob->paramDescriptor.isSetToParamWithNoSource(params::UNPATCHED_START
	                                                         + params::UNPATCHED_STUTTER_RATE)) {
		if (on) {
			beginStutter((ParamManagerForTimeline*)modelStack->paramManager);
		}
		else {
			endStutter((ParamManagerForTimeline*)modelStack->paramManager);
		}
		reassessRenderSkippingStatus(modelStack->addSoundFlags());

		return false;
	}

	// Switch delay pingpong
	else if (ourModKnob->paramDescriptor.isSetToParamWithNoSource(params::GLOBAL_DELAY_RATE)) {
		if (on) {
			if (runtimeFeatureSettings.get(RuntimeFeatureSettingType::AltGoldenKnobDelayParams)
			    == RuntimeFeatureStateToggle::On) {
				switchDelaySyncType();

				// if mod button is pressed, update mod button pop up
				if (Buttons::isButtonPressed(
				        deluge::hid::button::fromXY(modButtonX[modKnobMode], modButtonY[modKnobMode]))) {
					displayDelaySettings(on);
				}
				else {
					display->displayPopup(getDelaySyncTypeDisplayName());
				}
			}
			else {
				switchDelayPingPong();

				// if mod button is pressed, update mod button pop up
				if (Buttons::isButtonPressed(
				        deluge::hid::button::fromXY(modButtonX[modKnobMode], modButtonY[modKnobMode]))) {
					displayDelaySettings(on);
				}
				else {
					display->displayPopup(getDelayPingPongStatusDisplayName());
				}
			}
			return true;
		}
		else {
			return false;
		}
	}

	// Switch delay analog sim
	else if (ourModKnob->paramDescriptor.isSetToParamWithNoSource(params::GLOBAL_DELAY_FEEDBACK)) {
		if (on) {
			if (runtimeFeatureSettings.get(RuntimeFeatureSettingType::AltGoldenKnobDelayParams)
			    == RuntimeFeatureStateToggle::On) {
				switchDelaySyncLevel();

				// if mod button is pressed, update mod button pop up
				if (Buttons::isButtonPressed(
				        deluge::hid::button::fromXY(modButtonX[modKnobMode], modButtonY[modKnobMode]))) {
					displayDelaySettings(on);
				}
				else {
					char displayName[30];
					getDelaySyncLevelDisplayName(displayName);
					display->displayPopup(displayName);
				}
			}
			else {
				switchDelayAnalog();

				// if mod button is pressed, update mod button pop up
				if (Buttons::isButtonPressed(
				        deluge::hid::button::fromXY(modButtonX[modKnobMode], modButtonY[modKnobMode]))) {
					displayDelaySettings(on);
				}
				else {
					display->displayPopup(getDelayTypeDisplayName());
				}
			}
			return true;
		}
		else {
			return false;
		}
	}

	// Switch LPF mode
	else if (ourModKnob->paramDescriptor.isSetToParamWithNoSource(params::LOCAL_LPF_RESONANCE)) {
		if (on) {
			switchLPFMode();
			FilterType currentFilterType = FilterType::LPF;

			// if mod button is pressed, update mod button pop up
			if (Buttons::isButtonPressed(
			        deluge::hid::button::fromXY(modButtonX[modKnobMode], modButtonY[modKnobMode]))) {
				displayFilterSettings(on, currentFilterType);
			}
			else {
				display->displayPopup(getFilterModeDisplayName(currentFilterType));
			}
			return true;
		}
		else {
			return false;
		}
	}
	// Switch HPF mode
	else if (ourModKnob->paramDescriptor.isSetToParamWithNoSource(params::LOCAL_HPF_RESONANCE)) {
		if (on) {
			switchHPFMode();
			FilterType currentFilterType = FilterType::HPF;

			// if mod button is pressed, update mod button pop up
			if (Buttons::isButtonPressed(
			        deluge::hid::button::fromXY(modButtonX[modKnobMode], modButtonY[modKnobMode]))) {
				displayFilterSettings(on, currentFilterType);
			}
			else {
				display->displayPopup(getFilterModeDisplayName(currentFilterType));
			}
			return true;
		}
		else {
			return false;
		}
	}
	// Cycle through reverb presets
	else if (ourModKnob->paramDescriptor.isSetToParamWithNoSource(params::GLOBAL_REVERB_AMOUNT)) {
		if (on) {
			view.cycleThroughReverbPresets();

			// if mod button is pressed, update mod button pop up
			if (Buttons::isButtonPressed(
			        deluge::hid::button::fromXY(modButtonX[modKnobMode], modButtonY[modKnobMode]))) {
				displaySidechainAndReverbSettings(on);
			}
			else {
				display->displayPopup(view.getReverbPresetDisplayName(view.getCurrentReverbPreset()));
			}
		}
		return false;
	}

	// Switch sidechain sync level
	else if (ourModKnob->paramDescriptor.hasJustOneSource()
	         && ourModKnob->paramDescriptor.getTopLevelSource() == PatchSource::SIDECHAIN) {
		if (on) {
			int32_t insideWorldTickMagnitude;
			if (currentSong) { // Bit of a hack just referring to currentSong in here...
				insideWorldTickMagnitude =
				    (currentSong->insideWorldTickMagnitude + currentSong->insideWorldTickMagnitudeOffsetFromBPM);
			}
			else {
				insideWorldTickMagnitude = FlashStorage::defaultMagnitude;
			}

			if (sidechain.syncLevel == (SyncLevel)(7 - insideWorldTickMagnitude)) {
				sidechain.syncLevel = (SyncLevel)(9 - insideWorldTickMagnitude);
			}
			else {
				sidechain.syncLevel = (SyncLevel)(7 - insideWorldTickMagnitude);
			}

			// if mod button is pressed, update mod button pop up
			if (Buttons::isButtonPressed(
			        deluge::hid::button::fromXY(modButtonX[modKnobMode], modButtonY[modKnobMode]))) {
				displaySidechainAndReverbSettings(on);
			}
			else {
				display->displayPopup(getSidechainDisplayName());
			}
			return true;
		}
		else {
			return false;
		}
	}

	// Switching between LPF, HPF and EQ
	else if (ourModKnob->paramDescriptor.isSetToParamWithNoSource(params::LOCAL_LPF_FREQ)) {
		if (on && synth_mode::allowsFilterCycling(synthMode)) {
			ourModKnob->paramDescriptor.setToHaveParamOnly(params::LOCAL_HPF_FREQ);
			// Switch resonance too
			if (modKnobs[modKnobMode][1 - whichModEncoder].paramDescriptor.isSetToParamWithNoSource(
			        params::LOCAL_LPF_RESONANCE)) {
				modKnobs[modKnobMode][1 - whichModEncoder].paramDescriptor.setToHaveParamOnly(
				    params::LOCAL_HPF_RESONANCE);
			}
			FilterType currentFilterType = FilterType::HPF;

			// if mod button is pressed, update mod button pop up
			if (Buttons::isButtonPressed(
			        deluge::hid::button::fromXY(modButtonX[modKnobMode], modButtonY[modKnobMode]))) {
				displayFilterSettings(on, currentFilterType);
			}
			else {
				display->displayPopup(getFilterTypeDisplayName(currentFilterType));
			}
		}
		return false;
	}

	else if (ourModKnob->paramDescriptor.isSetToParamWithNoSource(params::LOCAL_HPF_FREQ)) {
		if (on && synth_mode::allowsFilterCycling(synthMode)) {
			ourModKnob->paramDescriptor.setToHaveParamOnly(params::UNPATCHED_START + params::UNPATCHED_TREBLE);
			// Switch resonance too
			if (modKnobs[modKnobMode][1 - whichModEncoder].paramDescriptor.isSetToParamWithNoSource(
			        params::LOCAL_HPF_RESONANCE)) {
				modKnobs[modKnobMode][1 - whichModEncoder].paramDescriptor.setToHaveParamOnly(params::UNPATCHED_START
				                                                                              + params::UNPATCHED_BASS);
			}
			FilterType currentFilterType = FilterType::EQ;

			// if mod button is pressed, update mod button pop up
			if (Buttons::isButtonPressed(
			        deluge::hid::button::fromXY(modButtonX[modKnobMode], modButtonY[modKnobMode]))) {
				displayFilterSettings(on, currentFilterType);
			}
			else {
				display->displayPopup(getFilterTypeDisplayName(currentFilterType));
			}
		}
		return false;
	}

	else if (ourModKnob->paramDescriptor.isSetToParamWithNoSource(params::UNPATCHED_START + params::UNPATCHED_TREBLE)) {
		if (on && synth_mode::allowsFilterCycling(synthMode)) {
			ourModKnob->paramDescriptor.setToHaveParamOnly(params::LOCAL_LPF_FREQ);
			// Switch resonance too
			if (modKnobs[modKnobMode][1 - whichModEncoder].paramDescriptor.isSetToParamWithNoSource(
			        params::UNPATCHED_START + params::UNPATCHED_BASS)) {
				modKnobs[modKnobMode][1 - whichModEncoder].paramDescriptor.setToHaveParamOnly(
				    params::LOCAL_LPF_RESONANCE);
			}
			FilterType currentFilterType = FilterType::LPF;

			// if mod button is pressed, update mod button pop up
			if (Buttons::isButtonPressed(
			        deluge::hid::button::fromXY(modButtonX[modKnobMode], modButtonY[modKnobMode]))) {
				displayFilterSettings(on, currentFilterType);
			}
			else {
				display->displayPopup(getFilterTypeDisplayName(currentFilterType));
			}
		}
		return false;
	}

	return false;
}

// modelStack may be NULL
void Sound::fastReleaseAllVoices(ModelStackWithSoundFlags* modelStack) {
	for (auto it = voices_.begin(); it != voices_.end();) {
		const ActiveVoice& voice = *it;
		bool stillGoing = voice->doFastRelease(SOFT_CULL_INCREMENT);

		if (!stillGoing) {
			this->checkVoiceExists(voice, "E212");
			this->freeActiveVoice(voice, modelStack, false); // Accepts NULL
			it = voices_.erase(it);
		}
		else {
			it++;
		}
	}
}

void Sound::prepareForHibernation() {
	wontBeRenderedForAWhile();
	detachSourcesFromAudioFiles();
}

// This can get called either for hibernation, or because drum now has no active noteRow
void Sound::wontBeRenderedForAWhile() {
	ModControllableAudio::wontBeRenderedForAWhile();

	killAllVoices(); // Can't remember if this is always necessary, but it is when this is called from
	                 // Instrumentclip::detachFromInstrument()

	getArp()->reset(); // Surely this shouldn't be quite necessary?
	sidechain.status = EnvelopeStage::OFF;

	// Tell it to just cut the MODFX tail - we needa change status urgently!
	reassessRenderSkippingStatus(nullptr, true);

	// If it still thinks it's meant to be rendering, we did something wrong
	if (ALPHA_OR_BETA_VERSION && !skippingRendering) {
		FREEZE_WITH_ERROR("E322");
	}
}

void Sound::detachSourcesFromAudioFiles() {
	for (int32_t s = 0; s < kNumSources; s++) {
		sources[s].detachAllAudioFiles();
	}
}

void Sound::deleteMultiRange(int32_t s, int32_t r) {
	// Because range storage is about to change, must unassign all voices, and make sure no more can be assigned
	// during memory allocation
	killAllVoices();
	// Deleting compacts the array, so the ranges after this one all move down. See
	// MultisampleRange::setAuditionSlot().
	MultisampleRange::clearAuditionSlot();
	AudioEngine::audioRoutineLocked = true;
	sources[s].ranges.getElement(r)->~MultiRange();
	sources[s].ranges.deleteAtIndex(r);
	AudioEngine::audioRoutineLocked = false;
}

// This function has to give the same outcome as Source::renderInStereo()
bool Sound::renderingVoicesInStereo(ModelStackWithSoundFlags* modelStack) {

	// audioDriver deciding we're rendering in mono overrides everything
	if (!AudioEngine::renderInStereo) {
		return false;
	}

	if (voices_.empty()) {
		return false;
	}

	// KEOS renders its stereo width (side pair) per channel, so its voices must render in stereo for the
	// WIDTH knob to do anything. The per-voice keosWide gate (voice.cpp) still decides whether a given
	// voice actually uses the side pair - width 0 stays on the cheap mono render and upmixes safely.
	if (synth_mode::usesKeosModels(synthMode)) {
		return true;
	}

	// Stereo live-input
	if ((sources[0].oscType == OscType::INPUT_STEREO || sources[1].oscType == OscType::INPUT_STEREO)
	    && (AudioEngine::micPluggedIn || AudioEngine::lineInPluggedIn)) {
		return true;
	}

	if (modelStack->paramManager->getPatchCableSet()->doesParamHaveSomethingPatchedToIt(params::LOCAL_PAN)) {
		return true;
	}

	if (unisonStereoSpread && numUnison > 1) {
		return true;
	}

	uint32_t mustExamineSourceInEachVoice = 0;

	// Have a look at what samples, if any, are in each Source
	for (int32_t s = 0; s < kNumSources; s++) {
		Source* source = &sources[s];

		// Just SAMPLE, because WAVETABLEs can't be stereo.
		if (source->oscType == OscType::SAMPLE && modelStack->checkSourceEverActive(s)) {

			int32_t numRanges = source->ranges.getNumElements();

			// A single range with variants holds several samples too, and they needn't all have the same number
			// of channels.
			bool singleRangeHasVariants = numRanges == 1 && source->hasMultisampleRanges()
			                              && static_cast<MultisampleRange*>(source->ranges.getElement(0))->rrCount > 0;

			// If multiple ranges, we have to come back and examine Voices to see which are in use
			if (numRanges > 1 || singleRangeHasVariants) {
				mustExamineSourceInEachVoice |= (1 << s);
			}

			// Or if just 1 range, we can examine it now
			else if (numRanges == 1) {
				MultiRange* range = source->ranges.getElement(0);
				AudioFileHolder* holder = range->getAudioFileHolder();

				if (holder->audioFile && holder->audioFile->numChannels == 2) {
					return true;
				}
			}
		}
	}

	// Ok, if that determined that either source has multiple samples (multisample ranges), we now have to
	// investigate each Voice
	if (mustExamineSourceInEachVoice) {
		for (const ActiveVoice& voice : voices_) {
			for (int32_t s = 0; s < kNumSources; s++) {
				if (mustExamineSourceInEachVoice & (1 << s)) {
					AudioFileHolder* holder = voice->guides[s].audioFileHolder;
					if (holder && holder->audioFile && holder->audioFile->numChannels == 2) {
						return true;
					}
				}
			}
		}
	}

	// No stereo stuff found - we're rendering in mono.
	return false;
}

const Sound::ActiveVoice& Sound::acquireVoice() noexcept(false) {
	auto count_toward_voice_limit = [](const ActiveVoice& voice) { return !voice->isCullFading(); };

	if (std::ranges::count_if(voices_, count_toward_voice_limit) >= maxVoiceCount) {
		this->terminateOneActiveVoice();
	}

	const ActiveVoice* voice = nullptr;
	try {
		voices_.push_back(AudioEngine::VoicePool::get().acquire(*this));
		voice = &voices_.back();
	} catch (deluge::exception e) { // Out-of-memory exception
		if (voices_.empty()) {
			throw deluge::exception::BAD_ALLOC;
		}
		// Guaranteed to have a voice to steal at this point,
		// and it's already in the activeVoices list
		voice = &this->stealOneActiveVoice();
	}

	return *voice;
}

// **** This is the main function that enacts the unassigning of the Voice
// modelStack can be NULL if you really insist
void Sound::freeActiveVoice(const ActiveVoice& voice, ModelStackWithSoundFlags* modelStack, bool erase) {
	voice->setAsUnassigned(modelStack);
	if (erase) {
		std::erase(voices_, voice);
	}
}

void Sound::killAllVoices() {
	DeferredNoteOns::forgetSound(this); // Nor start any that are still waiting

	// Reset invertReversed flag so all voices get its reverse settings back to normal
	invertReversed = false;

	for (const ActiveVoice& voice : voices_) {
		voice->setAsUnassigned(nullptr);
	}
	voices_.clear();
}

const Sound::ActiveVoice& Sound::getLowestPriorityVoice() const {
	// Compare by Voice priority (Voice::operator<=> on getPriorityRating()), NOT by the unique_ptr's
	// pointer value. `voices_` holds ActiveVoice == std::unique_ptr<Voice>, whose default ordering is by
	// address — so a bare max_element(voices_) selects the highest-addressed voice, which is both
	// semantically wrong (culls an arbitrary voice, not the lowest-priority one) and heap-layout-dependent
	// (it made the offline golden render depend on allocation addresses — see docs/dev/overread_hunt.md).
	return *std::ranges::max_element(voices_, [](const auto& a, const auto& b) { return *a < *b; });
}

const Sound::ActiveVoice& Sound::stealOneActiveVoice() {
	if (voices_.empty()) {
		FREEZE_WITH_ERROR("ENOV");
	};
	const ActiveVoice& voice = this->getLowestPriorityVoice();

	/// Reconstruct the voice
	this->freeActiveVoice(voice, nullptr, false);
	voice->~Voice();
	new (voice.get()) Voice(*this);

	return voice;
}

/// Force a voice to release very quickly - will be almost instant but not click
void Sound::terminateOneActiveVoice() {
	if (voices_.empty()) {
		return;
	}

	// The eligibility filter must apply to EVERY voice, including the first: seeding `best` with front()
	// unfiltered meant a just-fast-released front voice (highest rating, since FAST_RELEASE outranks every
	// sounding stage) absorbed every subsequent terminate in the same render window - so chords overran
	// maxVoiceCount and the limiter sometimes chopped held notes instead (issue #4721).
	ActiveVoice* best = nullptr;
	for (ActiveVoice& voice : voices_) {
		if (voice->isCullFading()) {
			continue;
		}
		if (best == nullptr || (*best)->getPriorityRating() < voice->getPriorityRating()) {
			best = &voice;
		}
	}

	if (best == nullptr) {
		return;
	}

	const ActiveVoice& voice = *best;
	// SOFT_CULL_INCREMENT = a 128-sample (~2.9 ms) fade, matching release 1.2's voice-limit steal. Faster rates
	// (the 4x, 32-sample sub-millisecond one) read as a pop on sustained material when a low maxVoices makes every
	// note-on steal (issue #4721).
	bool still_rendering = voice->doFastRelease(SOFT_CULL_INCREMENT);

	if (!still_rendering) {
		this->freeActiveVoice(voice);
	}
}

void Sound::forceReleaseOneActiveVoice() {
	if (voices_.empty()) {
		return;
	}

	// As in terminateOneActiveVoice: the filter must cover the first voice too, or an already-fast-releasing
	// front voice (highest rating) soaks up every call in the window.
	// Note isCullFading() only protects voices already fading at >= SOFT_CULL_INCREMENT; a voice fast-releasing
	// more slowly (increment in [4096, SOFT_CULL_INCREMENT)) is still eligible, so speedUpRelease() below doubles
	// it up to the cull-fade rate. This is intentional: a slow fade shouldn't be allowed to linger under load.
	ActiveVoice* best = nullptr;
	for (ActiveVoice& voice : voices_) {
		if (voice->isCullFading()) {
			continue;
		}
		if (best == nullptr || (*best)->getPriorityRating() < voice->getPriorityRating()) {
			best = &voice;
		}
	}

	if (best == nullptr) {
		return;
	}

	const ActiveVoice& voice = *best;

	bool still_rendering = voice->speedUpRelease();

	if (!still_rendering) {
		this->freeActiveVoice(voice);
	}
}

void Sound::checkVoiceExists(const ActiveVoice& voice, const char* error) const {
	if (std::ranges::find(voices_, voice) == voices_.end()) {
		FREEZE_WITH_ERROR(error);
	}
}

#pragma GCC diagnostic pop