/*
 * Copyright © 2016-2023 Synthstrom Audible Limited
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

#include "model/mod_controllable/mod_controllable_audio.h"
#include "ModFXProcessor.h"
#include "definitions_cxx.hpp"
#include "deluge/dsp/granular/GranularProcessor.h"
#include "deluge/model/settings/runtime_feature_settings.h"
#include "dsp/stereo_sample.h"
#include "dsp/stereo_width.h"
#include "gui/l10n/l10n.h"
#include "gui/ui/ui.h"
#include "gui/views/automation_view.h"
#include "gui/views/instrument_clip_view.h"
#include "gui/views/performance_view.h"
#include "gui/views/session_view.h"
#include "gui/views/view.h"
#include "io/debug/log.h"
#include "io/midi/midi_device.h"
#include "io/midi/midi_engine.h"
#include "io/midi/midi_takeover.h"
#include "mem_functions.h"
#include "model/clip/audio_clip.h"
#include "model/clip/instrument_clip.h"
#include "model/note/note_row.h"
#include "model/song/clip_iterators.h"
#include "model/song/song.h"
#include "modulation/automation/auto_param_snapshot.h"
#include "modulation/knob.h"
#include "modulation/params/param_set.h"
#include "modulation/patch/patch_cable_set.h"
#include "processing/engines/audio_engine.h"
#include "processing/sound/sound.h"
#include "storage/parameter_value_io.h"
#include "storage/storage_manager.h"
#include "util/comparison.h"
#include "util/fast_divide.h"
#include <algorithm>
#include <arm_neon.h>
#include <array>
#include <charconv>
#include <utility>

namespace params = deluge::modulation::params;

extern int32_t spareRenderingBuffer[][SSI_TX_BUFFER_NUM_SAMPLES];

ModControllableAudio::ModControllableAudio() {

	// Grain

	// EQ
	withoutTrebleL = 0;
	bassOnlyL = 0;
	withoutTrebleR = 0;
	bassOnlyR = 0;

	// Filters
	lpfMode = FilterMode::TRANSISTOR_24DB;
	hpfMode = FilterMode::HPLADDER;
	filterRoute = FilterRoute::HIGH_TO_LOW;

	// Sample rate reduction
	sampleRateReductionOnLastTime = false;

	// Saturation
	clippingAmount = 0;

	SyncLevel syncLevel;
	Song* song = preLoadedSong;
	if (!song) {
		song = currentSong;
	}
	if (song) {
		syncLevel = (SyncLevel)(8 - (song->insideWorldTickMagnitude + song->insideWorldTickMagnitudeOffsetFromBPM));
	}
	else {
		syncLevel = (SyncLevel)(8 - FlashStorage::defaultMagnitude);
	}
	delay.syncLevel = syncLevel;
}

ModControllableAudio::~ModControllableAudio() {
	// delay.discardBuffers(); // No! The DelayBuffers will themselves destruct and do this
	delete grainFX;
	delete trioFX;
	// Clip values point into these baselines, but nothing here points back to them, so this can't find or detach
	// them. The song removes everything it keeps bound to an owner before deleting it: Song::deleteOutput(),
	// Song::deleteSoundsWhichWontSound() and InstrumentClipView::deleteDrum() delete its backed-up parameters, and
	// builds with extra error-checking freeze with E470 if anything is still bound
	// (Song::checkNothingBoundToBaselinesOf()).
	freePresets();
}

PLACE_SDRAM_TEXT void ModControllableAudio::cloneFrom(ModControllableAudio* other) {
	clonePresetsFrom(*other);
	lpfMode = other->lpfMode;
	hpfMode = other->hpfMode;
	clippingAmount = other->clippingAmount;
	distortionMode = other->distortionMode;
	distortionModeInFile = other->distortionModeInFile;
	modFXType_ = other->modFXType_;
	bassFreq = other->bassFreq; // Eventually, these shouldn't be variables like this
	trebleFreq = other->trebleFreq;
	filterRoute = other->filterRoute;
	stereoWidth = other->stereoWidth;
	sidechain.cloneFrom(&other->sidechain);
	midi_knobs = other->midi_knobs; // Could fail if no RAM... not too big a concern
	delay = other->delay;
	stutterConfig = other->stutterConfig;
}

PLACE_SDRAM_TEXT void ModControllableAudio::initParams(ParamManager* paramManager) {

	UnpatchedParamSet* unpatchedParams = paramManager->getUnpatchedParamSet();

	unpatchedParams->params[params::UNPATCHED_BASS].setCurrentValueBasicForSetup(0);
	unpatchedParams->params[params::UNPATCHED_TREBLE].setCurrentValueBasicForSetup(0);
	unpatchedParams->params[params::UNPATCHED_BASS_FREQ].setCurrentValueBasicForSetup(0);
	unpatchedParams->params[params::UNPATCHED_TREBLE_FREQ].setCurrentValueBasicForSetup(0);

	// The arpeggiator's, in its owner's sequencer collection: an audio clip has none
	if (SequencerParamSet* sequencerParams = paramManager->getSequencerParamSet()) {
		sequencerParams->params[params::SEQUENCER_ARP_GATE].setCurrentValueBasicForSetup(0);
		sequencerParams->params[params::SEQUENCER_NOTE_PROBABILITY].setCurrentValueBasicForSetup(2147483647);
		sequencerParams->params[params::SEQUENCER_ARP_BASS_PROBABILITY].setCurrentValueBasicForSetup(-2147483648);
		sequencerParams->params[params::SEQUENCER_ARP_SWAP_PROBABILITY].setCurrentValueBasicForSetup(-2147483648);
		sequencerParams->params[params::SEQUENCER_ARP_GLIDE_PROBABILITY].setCurrentValueBasicForSetup(-2147483648);
		sequencerParams->params[params::SEQUENCER_REVERSE_PROBABILITY].setCurrentValueBasicForSetup(-2147483648);
		sequencerParams->params[params::SEQUENCER_ARP_CHORD_PROBABILITY].setCurrentValueBasicForSetup(-2147483648);
		sequencerParams->params[params::SEQUENCER_ARP_RATCHET_PROBABILITY].setCurrentValueBasicForSetup(-2147483648);
		sequencerParams->params[params::SEQUENCER_ARP_RATCHET_AMOUNT].setCurrentValueBasicForSetup(-2147483648);
		sequencerParams->params[params::SEQUENCER_ARP_SEQUENCE_LENGTH].setCurrentValueBasicForSetup(-2147483648);
		sequencerParams->params[params::SEQUENCER_ARP_CHORD_POLYPHONY].setCurrentValueBasicForSetup(-2147483648);
		sequencerParams->params[params::SEQUENCER_ARP_RHYTHM].setCurrentValueBasicForSetup(-2147483648);
		sequencerParams->params[params::SEQUENCER_SPREAD_VELOCITY].setCurrentValueBasicForSetup(-2147483648);
		sequencerParams->params[params::SEQUENCER_ARP_SPREAD_GATE].setCurrentValueBasicForSetup(-2147483648);
		sequencerParams->params[params::SEQUENCER_ARP_SPREAD_OCTAVE].setCurrentValueBasicForSetup(-2147483648);
	}

	Stutterer::initParams(paramManager);

	unpatchedParams->params[params::UNPATCHED_MOD_FX_OFFSET].setCurrentValueBasicForSetup(0);
	unpatchedParams->params[params::UNPATCHED_MOD_FX_FEEDBACK].setCurrentValueBasicForSetup(0);

	unpatchedParams->params[params::UNPATCHED_SAMPLE_RATE_REDUCTION].setCurrentValueBasicForSetup(-2147483648);

	unpatchedParams->params[params::UNPATCHED_BITCRUSHING].setCurrentValueBasicForSetup(-2147483648);

	unpatchedParams->params[params::UNPATCHED_SATURATION].setCurrentValueBasicForSetup(-2147483648);

	unpatchedParams->params[params::UNPATCHED_SIDECHAIN_SHAPE].setCurrentValueBasicForSetup(-601295438);
	unpatchedParams->params[params::UNPATCHED_COMPRESSOR_THRESHOLD].setCurrentValueBasicForSetup(0);
}

void ModControllableAudio::processFX(std::span<StereoSample> buffer, ModFXType modFXType, int32_t modFXRate,
                                     int32_t modFXDepth, const Delay::State& delayWorkingState, int32_t* postFXVolume,
                                     ParamManager* paramManager, bool anySoundComingIn, q31_t reverbSendAmount) {
	processModFX(buffer, modFXType, modFXRate, modFXDepth, postFXVolume, paramManager, anySoundComingIn,
	             reverbSendAmount);

	const auto values = paramManager->unpatchedRenderValues();
	processEQ(buffer, paramManager, values.get(params::UNPATCHED_BASS), values.get(params::UNPATCHED_TREBLE));

	delay.process(buffer, delayWorkingState);
}

void ModControllableAudio::processModFX(std::span<StereoSample> buffer, ModFXType modFXType, int32_t modFXRate,
                                        int32_t modFXDepth, int32_t* postFXVolume, ParamManager* paramManager,
                                        bool anySoundComingIn, q31_t reverbSendAmount) {
	if (modFXType == ModFXType::GRAIN) {
		processGrainFX(buffer, modFXRate, modFXDepth, postFXVolume, paramManager, anySoundComingIn, reverbSendAmount);
	}
	else if (modFXType == ModFXType::TRIO) {
		if (anySoundComingIn && trioFX == nullptr) [[unlikely]] {
			enableTrio(); // A clone, which shares the type but not the processor
		}
		if (trioFX != nullptr) {
			trioFX->process(buffer, modFXRate, modFXDepth,
			                paramManager->getUnpatchedValueForRender(params::UNPATCHED_MOD_FX_OFFSET),
			                paramManager->getUnpatchedValueForRender(params::UNPATCHED_MOD_FX_FEEDBACK),
			                anySoundComingIn);
		}
	}
	else {
		modfx.processModFX(buffer, modFXType, modFXRate, modFXDepth, postFXVolume, paramManager, anySoundComingIn);
	}
}

namespace {

/// The EQ on one channel, `stride` apart in its buffer. The state is worked on in locals, which the compiler would
/// otherwise have to reload after every store to the buffer
template <bool kBass, bool kTreble>
[[gnu::noinline]] void eqChannel(q31_t* sample, size_t count, size_t stride, int32_t bassFreq, int32_t bassAmount,
                                 int32_t trebleFreq, int32_t trebleAmount, int32_t& bassState, int32_t& trebleState) {
	int32_t bassOnly = bassState;
	int32_t withoutTreble = trebleState;
	for (; count != 0; count--, sample += stride) {
		q31_t value = *sample;
		q31_t trebleOnly = 0;
		if constexpr (kTreble) {
			withoutTreble += multiply_32x32_rshift32(value - withoutTreble, trebleFreq) << 1;
			trebleOnly = value - withoutTreble;
			value = withoutTreble; // Now has had the treble removed. Or is this bad?
		}
		if constexpr (kBass) {
			bassOnly += multiply_32x32_rshift32(value - bassOnly, bassFreq); // 33554432
		}
		if constexpr (kTreble) {
			value += multiply_32x32_rshift32(trebleOnly, trebleAmount) << 3;
		}
		if constexpr (kBass) {
			value += multiply_32x32_rshift32(bassOnly, bassAmount) << 3;
		}
		*sample = value;
	}
	bassState = bassOnly;
	trebleState = withoutTreble;
}

} // namespace

template <bool kStereo>
void ModControllableAudio::processEQ(q31_t* samples, size_t frames, ParamManager* paramManager, int32_t bass,
                                     int32_t treble) {
	const bool doBass = bass != 0;
	const bool doTreble = treble != 0;
	if (!doBass && !doTreble) {
		return;
	}
	const auto values = paramManager->unpatchedRenderValues();

	// Bass. No-change represented by 0. Off completely represented by -536870912
	int32_t positive = (bass >> 1) + 1073741824;
	const int32_t bassAmount = (multiply_32x32_rshift32_rounded(positive, positive) << 1) - 536870912;

	// Treble. No-change represented by 536870912
	positive = (treble >> 1) + 1073741824;
	const int32_t trebleAmount = multiply_32x32_rshift32_rounded(positive, positive) << 1;

	if (doBass) {
		bassFreq = getExp(120000000, (values.get(params::UNPATCHED_BASS_FREQ) >> 5) * 6);
	}
	if (doTreble) {
		trebleFreq = getExp(700000000, (values.get(params::UNPATCHED_TREBLE_FREQ) >> 5) * 6);
	}

	const auto channel = doBass ? (doTreble ? eqChannel<true, true> : eqChannel<true, false>) : eqChannel<false, true>;
	if constexpr (kStereo) {
		channel(samples, frames, 2, bassFreq, bassAmount, trebleFreq, trebleAmount, bassOnlyL, withoutTrebleL);
		channel(samples + 1, frames, 2, bassFreq, bassAmount, trebleFreq, trebleAmount, bassOnlyR, withoutTrebleR);
	}
	else {
		channel(samples, frames, 1, bassFreq, bassAmount, trebleFreq, trebleAmount, bassOnlyL, withoutTrebleL);
		if (doBass) {
			bassOnlyR = bassOnlyL;
		}
		if (doTreble) {
			withoutTrebleR = withoutTrebleL;
		}
	}
}

void ModControllableAudio::processEQ(std::span<StereoSample> buffer, ParamManager* paramManager, int32_t bass,
                                     int32_t treble) {
	processEQ<true>(reinterpret_cast<q31_t*>(buffer.data()), buffer.size(), paramManager, bass, treble);
}

void ModControllableAudio::processEQ(std::span<q31_t> buffer, ParamManager* paramManager, int32_t bass,
                                     int32_t treble) {
	processEQ<false>(buffer.data(), buffer.size(), paramManager, bass, treble);
}

bool ModControllableAudio::eqIsMono(int32_t bass, int32_t treble) const {
	// After stereo, two filters on the same input draw together until the gap is less than their coefficient can move
	// them by, and may stay that far apart
	auto alike = [](int32_t l, int32_t r, int32_t freq) {
		return l == r || multiply_32x32_rshift32(std::abs(l - r), freq) == 0;
	};
	return (bass == 0 || alike(bassOnlyL, bassOnlyR, bassFreq))
	       && (treble == 0 || alike(withoutTrebleL, withoutTrebleR, trebleFreq));
}

void ModControllableAudio::processGrainFX(std::span<StereoSample> buffer, int32_t modFXRate, int32_t modFXDepth,
                                          int32_t* postFXVolume, ParamManager* param_manager, bool anySoundComingIn,
                                          q31_t verbAmount) {
	// this shouldn't be possible but just in case
	if (anySoundComingIn && !grainFX) [[unlikely]] {
		enableGrain();
	}

	if (grainFX) {
		int32_t reverbSendAmountAndPostFXVolume = multiply_32x32_rshift32(*postFXVolume, verbAmount) << 5;
		grainFX->processGrainFX(
		    buffer, modFXRate, modFXDepth, param_manager->getUnpatchedValueForRender(params::UNPATCHED_MOD_FX_OFFSET),
		    param_manager->getUnpatchedValueForRender(params::UNPATCHED_MOD_FX_FEEDBACK), postFXVolume,
		    anySoundComingIn, currentSong->calculateBPM(), reverbSendAmountAndPostFXVolume);
	}
}

// Sends each sample to the reverb (if sendToReverb), then applies the volume, which first steps by the increment.
// Two samples at a time with NEON, doing exactly the scalar arithmetic in each lane: multiply_32x32_rshift32() is the
// top half of the 64-bit product, which is what vmull then vshrn #32 give.
template <bool sendToReverb>
[[gnu::always_inline]] static inline void
applyReverbSendAndVolume(std::span<StereoSample> buffer, int32_t* __restrict__ reverbBuffer,
                         int32_t reverbSendAmountAndPostFXVolume, int32_t volumeL, int32_t volumeR, int32_t incrementL,
                         int32_t incrementR) {
	StereoSample* __restrict__ sample = buffer.data();
	size_t numPairs = buffer.size() / 2;

	if (numPairs != 0) {
		// The volumes for the two samples in each pair, and how much they step by from one pair to the next. Unsigned
		// so that wrapping round is defined, as it is for the scalar adds
		uint32x4_t volume = {(uint32_t)volumeL + (uint32_t)incrementL, (uint32_t)volumeR + (uint32_t)incrementR,
		                     (uint32_t)volumeL + 2 * (uint32_t)incrementL,
		                     (uint32_t)volumeR + 2 * (uint32_t)incrementR};
		uint32x4_t step = {2 * (uint32_t)incrementL, 2 * (uint32_t)incrementR, 2 * (uint32_t)incrementL,
		                   2 * (uint32_t)incrementR};
		int32x2_t send = vdup_n_s32(reverbSendAmountAndPostFXVolume);

		for (size_t i = 0; i < numPairs; i++) {
			int32x4_t lr = vld1q_s32(&sample->l); // l0, r0, l1, r1

			if constexpr (sendToReverb) {
				int32x2_t sums = vpadd_s32(vget_low_s32(lr), vget_high_s32(lr)); // l0 + r0, l1 + r1
				int32x2_t toReverb = vshl_n_s32(vshrn_n_s64(vmull_s32(sums, send), 32), 1);
				vst1_s32(reverbBuffer, vadd_s32(vld1_s32(reverbBuffer), toReverb));
				reverbBuffer += 2;
			}

			int32x4_t volumeNow = vreinterpretq_s32_u32(volume);
			int32x2_t low = vshrn_n_s64(vmull_s32(vget_low_s32(lr), vget_low_s32(volumeNow)), 32);
			int32x2_t high = vshrn_n_s64(vmull_s32(vget_high_s32(lr), vget_high_s32(volumeNow)), 32);
			vst1q_s32(&sample->l, vshlq_n_s32(vcombine_s32(low, high), 5));

			volume = vaddq_u32(volume, step);
			sample += 2;
		}
		volumeL = (uint32_t)volumeL + 2 * numPairs * (uint32_t)incrementL;
		volumeR = (uint32_t)volumeR + 2 * numPairs * (uint32_t)incrementR;
	}

	// An odd one left over
	if (buffer.size() & 1) {
		if constexpr (sendToReverb) {
			*reverbBuffer += multiply_32x32_rshift32(sample->l + sample->r, reverbSendAmountAndPostFXVolume) << 1;
		}
		volumeL += incrementL;
		volumeR += incrementR;
		sample->l = multiply_32x32_rshift32(sample->l, volumeL) << 5;
		sample->r = multiply_32x32_rshift32(sample->r, volumeR) << 5;
	}
}

void ModControllableAudio::processReverbSendAndVolume(std::span<StereoSample> buffer, int32_t* reverbBuffer,
                                                      int32_t postFXVolume, int32_t postReverbVolume,
                                                      int32_t reverbSendAmount, int32_t pan,
                                                      bool doAmplitudeIncrement) {

	int32_t reverbSendAmountAndPostFXVolume = multiply_32x32_rshift32(postFXVolume, reverbSendAmount) << 5;

	int32_t postFXAndReverbVolumeL, postFXAndReverbVolumeR;
	postFXAndReverbVolumeL = postFXAndReverbVolumeR = (multiply_32x32_rshift32(postReverbVolume, postFXVolume) << 5);
	int32_t amplitudeIncrementL = 0;
	int32_t amplitudeIncrementR = 0;

	// The amplitude increment applies to the post-FX volume. We want to have it just so that we can respond better to
	// sidechain volume ducking, which is done through post-FX volume.
	if (doAmplitudeIncrement) {
		int32_t postReverbSendVolumeIncrement =
		    deluge::divideBySmall(postReverbVolume - postReverbVolumeLastTime, (int32_t)buffer.size());
		amplitudeIncrementL = amplitudeIncrementR =
		    (multiply_32x32_rshift32(postFXVolume, postReverbSendVolumeIncrement) << 5);
	}

	if (pan != 0 && AudioEngine::renderInStereo) {
		// Set up panning
		int32_t amplitudeL;
		int32_t amplitudeR;
		shouldDoPanning(pan, &amplitudeL, &amplitudeR);

		postFXAndReverbVolumeL = multiply_32x32_rshift32(postFXAndReverbVolumeL, amplitudeL) << 2;
		postFXAndReverbVolumeR = multiply_32x32_rshift32(postFXAndReverbVolumeR, amplitudeR) << 2;

		amplitudeIncrementL = multiply_32x32_rshift32(amplitudeIncrementL, amplitudeL) << 2;
		amplitudeIncrementR = multiply_32x32_rshift32(amplitudeIncrementR, amplitudeR) << 2;
	}

	// Send to reverb, and apply post-fx and post-reverb-send volume
	if (reverbSendAmount != 0) {
		applyReverbSendAndVolume<true>(buffer, reverbBuffer, reverbSendAmountAndPostFXVolume, postFXAndReverbVolumeL,
		                               postFXAndReverbVolumeR, amplitudeIncrementL, amplitudeIncrementR);
	}
	else {
		applyReverbSendAndVolume<false>(buffer, reverbBuffer, reverbSendAmountAndPostFXVolume, postFXAndReverbVolumeL,
		                                postFXAndReverbVolumeR, amplitudeIncrementL, amplitudeIncrementR);
	}

	// We've generated some sound. If reverb is happening, make note
	if (reverbSendAmount != 0) {
		AudioEngine::timeThereWasLastSomeReverb = AudioEngine::audioSampleTimer;
	}
	postReverbVolumeLastTime = postReverbVolume;
}

namespace {

bool isDistortionParam(int32_t unpatchedParam) {
	return unpatchedParam == params::UNPATCHED_BITCRUSHING || unpatchedParam == params::UNPATCHED_SAMPLE_RATE_REDUCTION;
}

} // namespace

PLACE_SDRAM_TEXT ModFXType ModControllableAudio::readModFXType(Deserializer& reader) {
	const ModFXType type = stringToFXType(reader.readTagOrAttributeValue());
	if (util::one_of(type, {ModFXType::WARBLE, ModFXType::DIMENSION})) {
		legacyConversions |= kLegacyModFXLevel;
	}
	else {
		legacyConversions &= ~kLegacyModFXLevel;
	}
	return type;
}

PLACE_SDRAM_TEXT void ModControllableAudio::convertLegacyParams(ParamManager& paramManager, uint32_t /*tickInverse*/,
                                                                int32_t /*effectiveLength*/) {
	if ((legacyConversions & kLegacyModFXLevel) == 0) {
		return;
	}
	UnpatchedParamSet& unpatched = *paramManager.getUnpatchedParamSet();
	if (auto off = modFXOffParam(); off.has_value() && !unpatched.params[*off].containsSomething(-2147483648)) {
		return;
	}
	// Automated feedback counts at its value when loaded
	const float gain =
	    modfx::legacyLevelDB(modFXType_, unpatched.params[params::UNPATCHED_MOD_FX_FEEDBACK].getCurrentValue());
	if (asSound() != nullptr) {
		paramManager.getPatchedParamSet()->shiftParamVolumeByDB(params::GLOBAL_VOLUME_POST_FX, gain);
	}
	else {
		unpatched.shiftParamVolumeByDB(params::UNPATCHED_VOLUME, gain);
	}
}

void ModControllableAudio::resolveLoadedDistortionMode(ParamManager* paramManager) {
	if (distortionModeInFile || distortionMode == DistortionMode::LEGACY) {
		return;
	}
	if (usesLegacyDistortion(paramManager)) {
		distortionMode = DistortionMode::LEGACY;
	}
}

bool ModControllableAudio::usesLegacyDistortion(ParamManager* paramManager) {
	if (clippingAmount != 0) {
		return true;
	}

	// Bitcrush or decimation on, or automated (so on somewhere, even if not where this was saved)
	if (paramManager != nullptr && paramManager->containsAnyMainParamCollections()) {
		UnpatchedParamSet* unpatchedParams = paramManager->getUnpatchedParamSet();
		const auto values = paramManager->unpatchedRenderValues();
		if (isBitcrushingEnabled(values.get(params::UNPATCHED_BITCRUSHING))
		    || isSRREnabled(values.get(params::UNPATCHED_SAMPLE_RATE_REDUCTION))
		    || unpatchedParams->params[params::UNPATCHED_BITCRUSHING].isAutomated()
		    || unpatchedParams->params[params::UNPATCHED_SAMPLE_RATE_REDUCTION].isAutomated()) {
			return true;
		}
	}

	// A MIDI controller learned to either, which could turn it up later
	return std::ranges::any_of(midi_knobs, [](const MIDIKnob& knob) {
		return knob.paramDescriptor.isJustAParam()
		       && isDistortionParam(knob.paramDescriptor.getJustTheParam() - params::UNPATCHED_START);
	});
}

template <bool kStereo>
void ModControllableAudio::processSmoothDistortion(q31_t* samples, size_t frames, ParamManager* paramManager,
                                                   float unit) {
	namespace smooth = deluge::dsp::smooth;
	const auto values = paramManager->unpatchedRenderValues();

	// Bitcrush first: it works on each sample alone, so it's the same before the hold as after it
	const int32_t bitcrushing_value = values.get(params::UNPATCHED_BITCRUSHING);
	if (isBitcrushingEnabled(bitcrushing_value)) {
		const float amount = smooth::knob(bitcrushing_value);
		smooth::bitcrush::process(samples, frames * (kStereo ? 2 : 1), smooth::bitcrush::settings(amount, unit));
	}

	const int32_t srr_value = values.get(params::UNPATCHED_SAMPLE_RATE_REDUCTION);
	if (!isSRREnabled(srr_value)) {
		sampleRateReductionOnLastTime = false;
		return;
	}

	// The hold's state lives in the legacy decimation's, which isn't running
	if (!sampleRateReductionOnLastTime) {
		sampleRateReductionOnLastTime = true;
		lowSampleRatePos = 0xFFFFFFFFu; // so the first sample is taken straight away
		grabbedSample.l = grabbedSample.r = 0;
	}
	const float amount = smooth::knob(srr_value);
	smooth::decimation::State state{lowSampleRatePos, grabbedSample.l, grabbedSample.r};
	smooth::decimation::process<kStereo>(samples, frames, smooth::decimation::increment(amount), state);
	lowSampleRatePos = state.phase;
	grabbedSample.l = state.heldL;
	grabbedSample.r = state.heldR;
}

bool ModControllableAudio::decimationIsMono(int32_t sampleRateReduction) const {
	if (!isSRREnabled(sampleRateReduction)) {
		return true; // The bitcrush keeps no state
	}
	auto same = [](const StereoSample& sample) { return sample.l == sample.r; };
	// Starting up clears all of it but the legacy one's lastGrabbedSample
	const bool starting = !sampleRateReductionOnLastTime;
	if (smoothDistortion()) {
		return starting || same(grabbedSample);
	}
	return same(lastGrabbedSample) && (starting || (same(grabbedSample) && same(lastSample)));
}

template <bool kStereo>
void ModControllableAudio::processDistortion(q31_t* samples, size_t frames, int32_t* postFXVolume,
                                             ParamManager* paramManager, float unit) {
	if (smoothDistortion()) {
		processSmoothDistortion<kStereo>(samples, frames, paramManager, unit);
		return;
	}

	constexpr size_t kChannels = kStereo ? 2 : 1;
	q31_t* const end = samples + frames * kChannels;

	const auto values = paramManager->unpatchedRenderValues();

	uint32_t bitCrushMaskForSRR = 0xFFFFFFFF;

	const int32_t srr_value = values.get(params::UNPATCHED_SAMPLE_RATE_REDUCTION);
	const int32_t bitcrushing_value = values.get(params::UNPATCHED_BITCRUSHING);
	bool srr_enabled = isSRREnabled(srr_value);

	// Bitcrushing ------------------------------------------------------------------------------
	if (isBitcrushingEnabled(bitcrushing_value)) {
		uint32_t positive_preset = (bitcrushing_value + 2147483648) >> 29;
		if (positive_preset > 4) {
			*postFXVolume >>= static_cast<int32_t>(positive_preset - 4);
		}

		// If not also doing SRR
		if (!srr_enabled) {
			uint32_t mask = 0xFFFFFFFF << (19 + (positive_preset));
			for (q31_t* sample = samples; sample != end; sample++) {
				*sample &= mask;
			}
		}

		else {
			bitCrushMaskForSRR = 0xFFFFFFFF << (18 + (positive_preset));
		}
	}

	// Sample rate reduction -------------------------------------------------------------------------------------
	if (srr_enabled) {

		// Set up for first time
		if (!sampleRateReductionOnLastTime) {
			sampleRateReductionOnLastTime = true;
			lastSample.l = lastSample.r = 0;
			grabbedSample.l = grabbedSample.r = 0;
			lowSampleRatePos = 0;
		}

		// This function, slightly unusually, uses 22 bits to represent "1". That's 4194304. I tried using 24, but stuff
		// started clipping off where I needed it if sample rate too low

		uint32_t positive_preset = srr_value + 2147483648;
		int32_t low_sample_rate_increment = getExp(4194304, static_cast<int32_t>(positive_preset >> 3));
		auto high_sample_rate_increment =
		    static_cast<int32_t>((uint32_t{0xFFFFFFFF} / (low_sample_rate_increment >> 6)) << 6);
		// auto high_sample_rate_increment = getExp(4194304, -(int32_t)(positive_preset >> 3)); // This would work
		// too

		// Work in locals, which the compiler would otherwise have to reload after every store to the buffer
		uint32_t lowPos = lowSampleRatePos;
		uint32_t highPos = highSampleRatePos;
		StereoSample last = lastSample;
		StereoSample grabbed = grabbedSample;
		StereoSample lastGrabbed = lastGrabbedSample;

		// One channel at a time does for both, a sample at a time
		auto grab = [&](q31_t StereoSample::* channel, q31_t sample, int32_t strength1, int32_t strength2) {
			lastGrabbed.*channel = grabbed.*channel; // What was current is now last
			grabbed.*channel = (multiply_32x32_rshift32_rounded(last.*channel, strength1 << 9)
			                    + multiply_32x32_rshift32_rounded(sample, strength2 << 9))
			                   & bitCrushMaskForSRR;
		};
		auto upsample = [&](q31_t StereoSample::* channel, int32_t strength1, int32_t strength2) {
			return (multiply_32x32_rshift32_rounded(lastGrabbed.*channel, strength1 << 9)
			        + multiply_32x32_rshift32_rounded(grabbed.*channel, strength2 << 9))
			       << 2;
		};

		for (q31_t* sample = samples; sample != end; sample += kChannels) {
			// Convert down.
			// If time to "grab" another sample for down-conversion...
			if (lowPos < 4194304) {
				int32_t strength2 = lowPos;
				int32_t strength1 = 4194303 - strength2;
				grab(&StereoSample::l, sample[0], strength1, strength2);
				if constexpr (kStereo) {
					grab(&StereoSample::r, sample[1], strength1, strength2);
				}

				// Set the "time" at which we want to "grab" our next sample for down-conversion.
				lowPos += low_sample_rate_increment;

				// "Re-sync" the up-conversion spinner.
				// I previously had it using strength2 instead of "lowSampleRatePos & 16777215", but that just works
				// better. Ah, writing the massive explanation would take ages.
				highPos = multiply_32x32_rshift32_rounded(static_cast<int32_t>(lowPos & 4194303),
				                                          high_sample_rate_increment << 8)
				          << 2;
			}
			lowPos -= 4194304; // We're one step closer to grabbing our next sample for down-conversion
			last.l = sample[0];
			if constexpr (kStereo) {
				last.r = sample[1];
			}

			// Convert up
			// Would only overshoot if we raised the sample rate during playback
			int32_t strength2 = std::min(highPos, (uint32_t)4194303);
			int32_t strength1 = 4194303 - strength2;
			sample[0] = upsample(&StereoSample::l, strength1, strength2);
			if constexpr (kStereo) {
				sample[1] = upsample(&StereoSample::r, strength1, strength2);
			}

			highPos += high_sample_rate_increment;
		}

		if constexpr (!kStereo) {
			last.r = last.l;
			grabbed.r = grabbed.l;
			lastGrabbed.r = lastGrabbed.l;
		}
		lowSampleRatePos = lowPos;
		highSampleRatePos = highPos;
		lastSample = last;
		grabbedSample = grabbed;
		lastGrabbedSample = lastGrabbed;
	}
	else {
		sampleRateReductionOnLastTime = false;
	}
}

void ModControllableAudio::processSRRAndBitcrushing(std::span<StereoSample> buffer, int32_t* postFXVolume,
                                                    ParamManager* paramManager, float unit) {
	processDistortion<true>(reinterpret_cast<q31_t*>(buffer.data()), buffer.size(), postFXVolume, paramManager, unit);
}

void ModControllableAudio::processSRRAndBitcrushing(std::span<q31_t> buffer, int32_t* postFXVolume,
                                                    ParamManager* paramManager, float unit) {
	processDistortion<false>(buffer.data(), buffer.size(), postFXVolume, paramManager, unit);
}

void ModControllableAudio::writeAttributesToFile(Serializer& writer) {
	writer.writeAttribute("modFXType", (char*)fxTypeToString(modFXType_));
	if (util::one_of(modFXType_, {ModFXType::WARBLE, ModFXType::DIMENSION})) {
		writer.writeAttribute("modFXVersion", kModFXVersion);
	}
	writer.writeAttribute("lpfMode", (char*)lpfTypeToString(lpfMode));
	// Community Firmware parameters (always write them after the official ones, just before closing the parent tag)
	writer.writeAttribute("hpfMode", (char*)lpfTypeToString(hpfMode));
	writer.writeAttribute("filterRoute", (char*)filterRouteToString(filterRoute));
	writer.writeAttribute("distortionMode", smoothDistortion() ? "smooth" : "legacy");
	if (clippingAmount) {
		writer.writeAttribute("clippingAmount", clippingAmount);
	}
	if (stereoWidth != 0) {
		writer.writeAttribute("stereoWidth", stereoWidth);
	}
}

void ModControllableAudio::writeTagsToFile(Serializer& writer, bool savingSong) {
	if (savingSong) {
		writePresetValuesToFile(writer);
	}
	// Delay
	writer.writeOpeningTagBeginning("delay");
	writer.writeAttribute("pingPong", delay.pingPong);
	writer.writeAttribute("analog", delay.analog);
	writer.writeAbsoluteSyncLevelToFile(currentSong, "syncLevel", delay.syncLevel, true);
	// Community Firmware parameters (always write them after the official ones, just before closing the parent tag)
	writer.writeSyncTypeToFile(currentSong, "syncType", delay.syncType, true);
	writer.closeTag();

	// MIDI knobs
	if (midi_knobs.size() > 0) {
		writer.writeArrayStart("midiKnobs");
		for (MIDIKnob& knob : midi_knobs) {
			writer.writeOpeningTagBeginning("midiKnob", true);
			knob.midiInput.writeAttributesToFile(
			    writer,
			    MIDI_MESSAGE_CC); // Writes channel and CC, but not device - we do that below.
			writer.writeAttribute("relative", knob.relative);
			writer.writeAttribute(
			    "controlsParam", params::paramNameForFile(unpatchedParamKind_, knob.paramDescriptor.getJustTheParam()));
			if (!knob.paramDescriptor.isJustAParam()) { // TODO: this only applies to Sounds
				writer.writeAttribute("patchAmountFromSource",
				                      sourceToString(knob.paramDescriptor.getTopLevelSource()));

				if (knob.paramDescriptor.hasSecondSource()) {
					writer.writeAttribute("patchAmountFromSecondSource",
					                      sourceToString(knob.paramDescriptor.getSecondSourceFromTop()));
				}
			}

			// Because we manually called LearnedMIDI::writeAttributesToFile() above, we have to give the MIDIDevice its
			// own tag, cos that can't be written as just an attribute.
			if (knob.midiInput.cable != nullptr) {
				writer.writeOpeningTagEnd();
				knob.midiInput.cable->writeReferenceToFile(writer);
				writer.writeClosingTag("midiKnob", true, true);
			}
			else {
				writer.closeTag();
			}
		}
		writer.writeArrayEnding("midiKnobs");
	}

	// Sidechain (renamed from "compressor" from the official firmware)
	writer.writeOpeningTagBeginning("sidechain");
	writer.writeAttribute("attack", sidechain.attack);
	writer.writeAttribute("release", sidechain.release);
	writer.writeAbsoluteSyncLevelToFile(currentSong, "syncLevel", sidechain.syncLevel, true);
	// Community Firmware parameters (always write them after the official ones, just before closing the parent tag)
	writer.writeSyncTypeToFile(currentSong, "syncType", sidechain.syncType, true);
	writer.closeTag();

	// Audio compressor (this section is all new so we write it at the end)
	writer.writeOpeningTagBeginning("audioCompressor");
	writer.writeAttribute("attack", compressor.getAttack());
	writer.writeAttribute("release", compressor.getRelease());
	writer.writeAttribute("thresh", compressor.getThreshold());
	writer.writeAttribute("ratio", compressor.getRatio());
	writer.writeAttribute("compHPF", compressor.getSidechain());
	writer.writeAttribute("compBlend", compressor.getBlend());
	writer.closeTag();

	// Stutter
	writer.writeOpeningTagBeginning("stutter");
	writer.writeAttribute("quantized", stutterConfig.quantized);
	writer.writeAttribute("reverse", stutterConfig.reversed);
	writer.writeAttribute("pingPong", stutterConfig.pingPong);
	writer.closeTag();
}

void ModControllableAudio::writeParamAttributesToFile(Serializer& writer, ParamManager* paramManager,
                                                      bool writeAutomation, int32_t* valuesForOverride) {
	// A song holds the parameters in the tags writeParamTagsToFile() writes.
	if (writeAutomation) {
		return;
	}
	UnpatchedParamSet* unpatchedParams = paramManager->getUnpatchedParamSet();

	unpatchedParams->writeParamAsAttribute(writer, "stutterRate", params::UNPATCHED_STUTTER_RATE, writeAutomation,
	                                       false, valuesForOverride);
	unpatchedParams->writeParamAsAttribute(writer, "sampleRateReduction", params::UNPATCHED_SAMPLE_RATE_REDUCTION,
	                                       writeAutomation, false, valuesForOverride);
	unpatchedParams->writeParamAsAttribute(writer, "bitCrush", params::UNPATCHED_BITCRUSHING, writeAutomation, false,
	                                       valuesForOverride);
	unpatchedParams->writeParamAsAttribute(writer, "modFXOffset", params::UNPATCHED_MOD_FX_OFFSET, writeAutomation,
	                                       false, valuesForOverride);
	unpatchedParams->writeParamAsAttribute(writer, "modFXFeedback", params::UNPATCHED_MOD_FX_FEEDBACK, writeAutomation,
	                                       false, valuesForOverride);
	// Community Firmware parameters (always write them after the official ones, just before closing the parent tag)
	unpatchedParams->writeParamAsAttribute(writer, "compressorThreshold", params::UNPATCHED_COMPRESSOR_THRESHOLD,
	                                       writeAutomation, false, valuesForOverride);
	unpatchedParams->writeParamAsAttribute(writer, "saturation", params::UNPATCHED_SATURATION, writeAutomation, false,
	                                       valuesForOverride);

	// The arpeggiator's, in the sequencer collection: an audio clip has none
	SequencerParamSet* sequencerParams = paramManager->getSequencerParamSet();
	if (sequencerParams == nullptr) {
		return;
	}
	sequencerParams->writeParamAsAttribute(writer, "arpeggiatorGate", params::SEQUENCER_ARP_GATE, writeAutomation);
	sequencerParams->writeParamAsAttribute(writer, "noteProbability", params::SEQUENCER_NOTE_PROBABILITY,
	                                       writeAutomation);
	sequencerParams->writeParamAsAttribute(writer, "bassProbability", params::SEQUENCER_ARP_BASS_PROBABILITY,
	                                       writeAutomation);
	sequencerParams->writeParamAsAttribute(writer, "swapProbability", params::SEQUENCER_ARP_SWAP_PROBABILITY,
	                                       writeAutomation);
	sequencerParams->writeParamAsAttribute(writer, "glideProbability", params::SEQUENCER_ARP_GLIDE_PROBABILITY,
	                                       writeAutomation);
	sequencerParams->writeParamAsAttribute(writer, "reverseProbability", params::SEQUENCER_REVERSE_PROBABILITY,
	                                       writeAutomation);
	sequencerParams->writeParamAsAttribute(writer, "chordProbability", params::SEQUENCER_ARP_CHORD_PROBABILITY,
	                                       writeAutomation);
	sequencerParams->writeParamAsAttribute(writer, "ratchetProbability", params::SEQUENCER_ARP_RATCHET_PROBABILITY,
	                                       writeAutomation);
	sequencerParams->writeParamAsAttribute(writer, "ratchetAmount", params::SEQUENCER_ARP_RATCHET_AMOUNT,
	                                       writeAutomation);
	sequencerParams->writeParamAsAttribute(writer, "sequenceLength", params::SEQUENCER_ARP_SEQUENCE_LENGTH,
	                                       writeAutomation);
	sequencerParams->writeParamAsAttribute(writer, "chordPolyphony", params::SEQUENCER_ARP_CHORD_POLYPHONY,
	                                       writeAutomation);
	sequencerParams->writeParamAsAttribute(writer, "rhythm", params::SEQUENCER_ARP_RHYTHM, writeAutomation);
	sequencerParams->writeParamAsAttribute(writer, "spreadVelocity", params::SEQUENCER_SPREAD_VELOCITY,
	                                       writeAutomation);
	sequencerParams->writeParamAsAttribute(writer, "spreadGate", params::SEQUENCER_ARP_SPREAD_GATE, writeAutomation);
	sequencerParams->writeParamAsAttribute(writer, "spreadOctave", params::SEQUENCER_ARP_SPREAD_OCTAVE,
	                                       writeAutomation);
}

namespace {
// Writes a set's parameters into the tag open, each keyed by name, its string holding its whole state.
void writeLayeredParams(Serializer& writer, ParamSet* set, params::Kind kind, params::ParamType first) {
	for (int32_t p = 0; p < set->getNumParams(); ++p) {
		char const* name = params::paramKeyForFile(kind, first + p);
		if (strcmp(name, "none") == 0) {
			continue;
		}
		// Copy each parameter just before writing it: writing can run playback and MIDI input, which may change it.
		AutoParamSnapshot copy;
		if (!copy.take(set->params[p], set->getClipValueStorage(p))) {
			// The copy then has no curve. Fail the save.
			writer.reportError(Error::INSUFFICIENT_RAM);
		}
		writer.insertCommaIfNeeded();
		writer.write("\n");
		writer.printIndents();
		writer.writeTagNameAndSeperator(name);
		writer.write("\"");
		copy.param().writeLayeredToFile(writer);
		writer.write("\"");
	}
}
} // namespace

// A song holds a fixed collection's parameters in one tag, keyed by name. Each one's string holds its whole state. The
// sequencer collection's go in the unpatched tag, as they once were unpatched parameters.
void ModControllableAudio::writeLayeredParamTags(Serializer& writer, ParamManager* paramManager) {
	for (auto* summary = paramManager->summaries; summary != paramManager->paramCollectionsEnd(); ++summary) {
		auto kind = summary->paramCollection->getParamKind();
		bool patched = kind == params::Kind::PATCHED;
		if (!patched && kind != params::Kind::UNPATCHED_SOUND && kind != params::Kind::UNPATCHED_GLOBAL) {
			continue;
		}
		writer.writeOpeningTagBeginning(patched ? "layeredPatchedParams" : "layeredUnpatchedParams");
		writeLayeredParams(writer, static_cast<ParamSet*>(summary->paramCollection), kind,
		                   patched ? 0 : params::UNPATCHED_START);
		if (!patched) {
			if (SequencerParamSet* sequencer = paramManager->getSequencerParamSet()) {
				writeLayeredParams(writer, sequencer, params::Kind::SEQUENCER, params::SEQUENCER_START);
			}
		}
		writer.closeTag();
	}
}

// Reads a tag written by writeLayeredParamTags(). Returns whether tagName was one.
bool ModControllableAudio::readLayeredParamTag(Deserializer& reader, char const* tagName,
                                               ParamManagerForTimeline* paramManager, int32_t readAutomationUpToPos) {
	bool patched = strcmp(tagName, "layeredPatchedParams") == 0;
	if (!patched && strcmp(tagName, "layeredUnpatchedParams") != 0) {
		return false;
	}
	ParamCollectionSummary* summary = paramManager->getUnpatchedParamSetSummary();
	if (patched) {
		summary =
		    paramManager->getExpressionParamSetOffset() >= 3 ? paramManager->getPatchedParamSetSummary() : nullptr;
	}
	auto* set = (summary != nullptr) ? static_cast<ParamSet*>(summary->paramCollection) : nullptr;
	// The unpatched tag also holds the sequencer collection's, which were unpatched parameters once.
	ParamCollectionSummary* sequencer_summary = patched ? nullptr : paramManager->getSequencerParamSetSummary();
	auto readSequencerParam = [&](char const* name, Deserializer& value) {
		if (sequencer_summary == nullptr || !value.valueIsString()) {
			return;
		}
		auto* sequencer = static_cast<ParamSet*>(sequencer_summary->paramCollection);
		params::ParamType id = params::fileKeyToParam(params::Kind::SEQUENCER, name);
		int32_t p = id - params::SEQUENCER_START;
		if (id != util::to_underlying(params::GLOBAL_NONE) && p < sequencer->getNumParams()) {
			sequencer->readLayeredParam(value, sequencer_summary, p, readAutomationUpToPos);
		}
	};
	readNamedParameterObject(reader, patched ? "layeredPatchedParams" : "layeredUnpatchedParams",
	                         [&](char const* name, Deserializer& value) {
		                         if (set == nullptr) {
			                         return;
		                         }
		                         auto kind = set->getParamKind();
		                         params::ParamType id = util::to_underlying(params::GLOBAL_NONE);
		                         if (kind == params::Kind::PATCHED || kind == params::Kind::UNPATCHED_SOUND
		                             || kind == params::Kind::UNPATCHED_GLOBAL) {
			                         id = params::fileKeyToParam(kind, name);
		                         }
		                         else {
			                         // A set whose owner hasn't named its kind yet. A name belongs to one kind only.
			                         id = params::fileKeyToParam(params::Kind::UNPATCHED_SOUND, name);
			                         if (id == util::to_underlying(params::GLOBAL_NONE)) {
				                         id = params::fileKeyToParam(params::Kind::UNPATCHED_GLOBAL, name);
			                         }
		                         }
		                         int32_t p = patched ? id : id - params::UNPATCHED_START;
		                         if (id != util::to_underlying(params::GLOBAL_NONE) && p >= 0 && p < set->getNumParams()
		                             && value.valueIsString()) {
			                         set->readLayeredParam(value, summary, p, readAutomationUpToPos);
		                         }
		                         else if (id == util::to_underlying(params::GLOBAL_NONE)) {
			                         readSequencerParam(name, value);
		                         }
	                         });
	return true;
}

void ModControllableAudio::writeParamTagsToFile(Serializer& writer, ParamManager* paramManager, bool writeAutomation,
                                                int32_t* valuesForOverride) {
	if (writeAutomation) {
		writeLayeredParamTags(writer, paramManager);
		return;
	}
	UnpatchedParamSet* unpatchedParams = paramManager->getUnpatchedParamSet();

	writer.writeOpeningTagBeginning("equalizer");
	unpatchedParams->writeParamAsAttribute(writer, "bass", params::UNPATCHED_BASS, writeAutomation, false,
	                                       valuesForOverride);
	unpatchedParams->writeParamAsAttribute(writer, "treble", params::UNPATCHED_TREBLE, writeAutomation, false,
	                                       valuesForOverride);
	unpatchedParams->writeParamAsAttribute(writer, "bassFrequency", params::UNPATCHED_BASS_FREQ, writeAutomation, false,
	                                       valuesForOverride);
	unpatchedParams->writeParamAsAttribute(writer, "trebleFrequency", params::UNPATCHED_TREBLE_FREQ, writeAutomation,
	                                       false, valuesForOverride);
	writer.closeTag();
}

bool ModControllableAudio::readParamTagFromFile(Deserializer& reader, char const* tagName,
                                                ParamManagerForTimeline* paramManager, int32_t readAutomationUpToPos) {
	ParamCollectionSummary* unpatchedParamsSummary = paramManager->getUnpatchedParamSetSummary();
	UnpatchedParamSet* unpatchedParams = (UnpatchedParamSet*)unpatchedParamsSummary->paramCollection;
	// The arpeggiator's, read into the sequencer collection: a file's names haven't changed. A manager without one, an
	// audio clip's, skips them.
	auto readSequencerParam = [&](int32_t p) {
		ParamCollectionSummary* summary = paramManager->getSequencerParamSetSummary();
		if (summary != nullptr && p < static_cast<ParamSet*>(summary->paramCollection)->getNumParams()) {
			static_cast<ParamSet*>(summary->paramCollection)->readParam(reader, summary, p, readAutomationUpToPos);
		}
	};

	if (readLayeredParamTag(reader, tagName, paramManager, readAutomationUpToPos)) {
		return true;
	}

	if (!strcmp(tagName, "equalizer")) {
		reader.match('{');
		while (*(tagName = reader.readNextTagOrAttributeName())) {
			if (!strcmp(tagName, "bass")) {
				unpatchedParams->readParam(reader, unpatchedParamsSummary, params::UNPATCHED_BASS,
				                           readAutomationUpToPos);
				reader.exitTag("bass");
			}
			else if (!strcmp(tagName, "treble")) {
				unpatchedParams->readParam(reader, unpatchedParamsSummary, params::UNPATCHED_TREBLE,
				                           readAutomationUpToPos);
				reader.exitTag("treble");
			}
			else if (!strcmp(tagName, "bassFrequency")) {
				unpatchedParams->readParam(reader, unpatchedParamsSummary, params::UNPATCHED_BASS_FREQ,
				                           readAutomationUpToPos);
				reader.exitTag("bassFrequency");
			}
			else if (!strcmp(tagName, "trebleFrequency")) {
				unpatchedParams->readParam(reader, unpatchedParamsSummary, params::UNPATCHED_TREBLE_FREQ,
				                           readAutomationUpToPos);
				reader.exitTag("trebleFrequency");
			}
			else {
				reader.exitTag(tagName);
			}
		}
		reader.exitTag("equalizer", true);
	}

	else if (!strcmp(tagName, "stutterRate")) {
		unpatchedParams->readParam(reader, unpatchedParamsSummary, params::UNPATCHED_STUTTER_RATE,
		                           readAutomationUpToPos);
		reader.exitTag("stutterRate");
	}

	else if (!strcmp(tagName, "sampleRateReduction")) {
		unpatchedParams->readParam(reader, unpatchedParamsSummary, params::UNPATCHED_SAMPLE_RATE_REDUCTION,
		                           readAutomationUpToPos);
		reader.exitTag("sampleRateReduction");
	}

	else if (!strcmp(tagName, "bitCrush")) {
		unpatchedParams->readParam(reader, unpatchedParamsSummary, params::UNPATCHED_BITCRUSHING,
		                           readAutomationUpToPos);
		reader.exitTag("bitCrush");
	}

	else if (!strcmp(tagName, "modFXOffset")) {
		unpatchedParams->readParam(reader, unpatchedParamsSummary, params::UNPATCHED_MOD_FX_OFFSET,
		                           readAutomationUpToPos);
		reader.exitTag("modFXOffset");
	}

	else if (!strcmp(tagName, "modFXFeedback")) {
		unpatchedParams->readParam(reader, unpatchedParamsSummary, params::UNPATCHED_MOD_FX_FEEDBACK,
		                           readAutomationUpToPos);
		reader.exitTag("modFXFeedback");
	}
	else if (!strcmp(tagName, "compressorThreshold")) {
		unpatchedParams->readParam(reader, unpatchedParamsSummary, params::UNPATCHED_COMPRESSOR_THRESHOLD,
		                           readAutomationUpToPos);
		reader.exitTag("compressorThreshold");
	}
	else if (!strcmp(tagName, "saturation")) {
		unpatchedParams->readParam(reader, unpatchedParamsSummary, params::UNPATCHED_SATURATION, readAutomationUpToPos);
		reader.exitTag("saturation");
	}

	// Arpeggiator stuff

	else if (!strcmp(tagName, "arpeggiatorGate")) {
		readSequencerParam(params::SEQUENCER_ARP_GATE);
		reader.exitTag("arpeggiatorGate");
	}

	else if (!strcmp(tagName, "ratchetAmount")) {
		readSequencerParam(params::SEQUENCER_ARP_RATCHET_AMOUNT);
		reader.exitTag("ratchetAmount");
	}

	else if (!strcmp(tagName, "ratchetProbability")) {
		readSequencerParam(params::SEQUENCER_ARP_RATCHET_PROBABILITY);
		reader.exitTag("ratchetProbability");
	}

	else if (!strcmp(tagName, "chordPolyphony")) {
		readSequencerParam(params::SEQUENCER_ARP_CHORD_POLYPHONY);
		reader.exitTag("chordPolyphony");
	}

	else if (!strcmp(tagName, "chordProbability")) {
		readSequencerParam(params::SEQUENCER_ARP_CHORD_PROBABILITY);
		reader.exitTag("chordProbability");
	}

	else if (!strcmp(tagName, "reverseProbability")) {
		readSequencerParam(params::SEQUENCER_REVERSE_PROBABILITY);
		reader.exitTag("reverseProbability");
	}

	else if (!strcmp(tagName, "bassProbability")) {
		readSequencerParam(params::SEQUENCER_ARP_BASS_PROBABILITY);
		reader.exitTag("bassProbability");
	}

	else if (!strcmp(tagName, "swapProbability")) {
		readSequencerParam(params::SEQUENCER_ARP_SWAP_PROBABILITY);
		reader.exitTag("swapProbability");
	}

	else if (!strcmp(tagName, "glideProbability")) {
		readSequencerParam(params::SEQUENCER_ARP_GLIDE_PROBABILITY);
		reader.exitTag("glideProbability");
	}

	else if (!strcmp(tagName, "noteProbability")) {
		readSequencerParam(params::SEQUENCER_NOTE_PROBABILITY);
		reader.exitTag("noteProbability");
	}

	else if (!strcmp(tagName, "sequenceLength")) {
		readSequencerParam(params::SEQUENCER_ARP_SEQUENCE_LENGTH);
		reader.exitTag("sequenceLength");
	}

	else if (!strcmp(tagName, "rhythm")) {
		readSequencerParam(params::SEQUENCER_ARP_RHYTHM);
		reader.exitTag("rhythm");
	}

	else if (!strcmp(tagName, "spreadVelocity")) {
		readSequencerParam(params::SEQUENCER_SPREAD_VELOCITY);
		reader.exitTag("spreadVelocity");
	}

	else if (!strcmp(tagName, "spreadGate")) {
		readSequencerParam(params::SEQUENCER_ARP_SPREAD_GATE);
		reader.exitTag("spreadGate");
	}

	else if (!strcmp(tagName, "spreadOctave")) {
		readSequencerParam(params::SEQUENCER_ARP_SPREAD_OCTAVE);
		reader.exitTag("spreadOctave");
	}

	else {
		return false;
	}

	return true;
}

// paramManager is optional
Error ModControllableAudio::readTagFromFile(Deserializer& reader, char const* tagName,
                                            ParamManagerForTimeline* paramManager, int32_t readAutomationUpToPos,
                                            ArpeggiatorSettings* arpSettings, Song* song) {

	int32_t p;

	if (Error result = readPresetValuesTag(reader, tagName); result != Error::RESULT_TAG_UNUSED) {
		return result;
	}

	if (!strcmp(tagName, "lpfMode")) {
		lpfMode = stringToLPFType(reader.readTagOrAttributeValue());
		// The lowpass gate needs a voice (offersLowpassGate). A kit's, audio clip's or song's filter saved with it (it
		// isn't offered there, so only a hand-edited file would have it) gets the nearest lowpass: the 12 dB ladder,
		// the same slope
		if (lpfMode == FilterMode::LPG && !offersLowpassGate()) {
			lpfMode = FilterMode::TRANSISTOR_12DB;
		}
		reader.exitTag("lpfMode");
	}
	else if (!strcmp(tagName, "hpfMode")) {
		hpfMode = stringToLPFType(reader.readTagOrAttributeValue());
		reader.exitTag("hpfMode");
	}
	else if (!strcmp(tagName, "filterRoute")) {
		filterRoute = stringToFilterRoute(reader.readTagOrAttributeValue());
		reader.exitTag("filterRoute");
	}

	else if (!strcmp(tagName, "modFXVersion")) {
		if (reader.readTagOrAttributeValueInt() >= kModFXVersion) {
			legacyConversions &= ~kLegacyModFXLevel;
		}
		reader.exitTag("modFXVersion");
	}

	else if (!strcmp(tagName, "clippingAmount")) {
		clippingAmount = reader.readTagOrAttributeValueInt();
		reader.exitTag("clippingAmount");
	}

	else if (!strcmp(tagName, "stereoWidth")) {
		stereoWidth = std::clamp<int32_t>(reader.readTagOrAttributeValueInt(), -deluge::dsp::kMaxStereoWidth,
		                                  deluge::dsp::kMaxStereoWidth);
		reader.exitTag("stereoWidth");
	}

	else if (!strcmp(tagName, "distortionMode")) {
		distortionMode =
		    strcmp(reader.readTagOrAttributeValue(), "legacy") ? DistortionMode::SMOOTH : DistortionMode::LEGACY;
		distortionModeInFile = true;
		reader.exitTag("distortionMode");
	}

	// Arpeggiator

	else if (!strcmp(tagName, "arpeggiator") && arpSettings != nullptr) {
		// Set default values in case they are not configured
		arpSettings->syncType = SYNC_TYPE_EVEN;
		arpSettings->syncLevel = SYNC_LEVEL_NONE;
		reader.match('{');
		while (*(tagName = reader.readNextTagOrAttributeName())) {
			bool readAndExited = arpSettings->readCommonTagsFromFile(reader, tagName, song);
			if (!readAndExited) {
				reader.exitTag(tagName);
			}
		}

		reader.exitTag("arpeggiator", true);
	}

	// Stutter

	else if (!strcmp(tagName, "stutter")) {
		// Set default values in case they are not configured
		stutterConfig.useSongStutter = true;
		stutterConfig.quantized = true;
		stutterConfig.reversed = false;
		stutterConfig.pingPong = false;
		reader.match('{');
		while (*(tagName = reader.readNextTagOrAttributeName())) {
			if (!strcmp(tagName, "quantized")) {
				int32_t contents = reader.readTagOrAttributeValueInt();
				stutterConfig.quantized = static_cast<bool>(std::clamp(contents, 0_i32, 1_i32));
				reader.exitTag("quantized");
			}
			else if (!strcmp(tagName, "reverse")) {
				int32_t contents = reader.readTagOrAttributeValueInt();
				stutterConfig.reversed = static_cast<bool>(std::clamp(contents, 0_i32, 1_i32));
				reader.exitTag("reverse");
			}
			else if (!strcmp(tagName, "pingPong")) {
				int32_t contents = reader.readTagOrAttributeValueInt();
				stutterConfig.pingPong = static_cast<bool>(std::clamp(contents, 0_i32, 1_i32));
				reader.exitTag("pingPong");
			}
			else {
				reader.exitTag(tagName);
			}
		}
		reader.exitTag("stutter", true);
	}

	else if (!strcmp(tagName, "delay")) {
		// Set default values in case they are not configured
		delay.syncType = SYNC_TYPE_EVEN;
		delay.syncLevel = SYNC_LEVEL_NONE;
		reader.match('{');
		while (*(tagName = reader.readNextTagOrAttributeName())) {

			// These first two ensure compatibility with old files (pre late 2016 I think?)
			if (!strcmp(tagName, "feedback")) {
				p = params::GLOBAL_DELAY_FEEDBACK;
doReadPatchedParam:
				if (paramManager) {
					if (!paramManager->containsAnyMainParamCollections()) {
						Error error = Sound::createParamManagerForLoading(paramManager);
						if (error != Error::NONE) {
							return error;
						}
					}
					ParamCollectionSummary* patchedParamsSummary = paramManager->getPatchedParamSetSummary();
					PatchedParamSet* patchedParams = (PatchedParamSet*)patchedParamsSummary->paramCollection;
					patchedParams->readParam(reader, patchedParamsSummary, params::GLOBAL_DELAY_FEEDBACK,
					                         readAutomationUpToPos);
				}
				reader.exitTag();
			}
			else if (!strcmp(tagName, "rate")) {
				p = params::GLOBAL_DELAY_RATE;
				goto doReadPatchedParam;
			}

			else if (!strcmp(tagName, "pingPong")) {
				int32_t contents = reader.readTagOrAttributeValueInt();
				delay.pingPong = static_cast<bool>(std::clamp(contents, 0_i32, 1_i32));
				reader.exitTag("pingPong");
			}
			else if (!strcmp(tagName, "analog")) {
				int32_t contents = reader.readTagOrAttributeValueInt();
				delay.analog = static_cast<bool>(std::clamp(contents, 0_i32, 1_i32));
				reader.exitTag("analog");
			}
			else if (!strcmp(tagName, "syncType")) {
				delay.syncType = (SyncType)reader.readTagOrAttributeValueInt();
				reader.exitTag("syncType");
			}
			else if (!strcmp(tagName, "syncLevel")) {
				delay.syncLevel =
				    (SyncLevel)song->convertSyncLevelFromFileValueToInternalValue(reader.readTagOrAttributeValueInt());
				reader.exitTag("syncLevel");
			}
			else {
				reader.exitTag(tagName);
			}
		}
		reader.exitTag("delay", true);
	}

	else if (!strcmp(tagName, "audioCompressor")) {
		reader.match('{');
		while (*(tagName = reader.readNextTagOrAttributeName())) {
			if (!strcmp(tagName, "attack")) {
				q31_t masterCompressorAttack = reader.readTagOrAttributeValueInt();
				compressor.setAttack(masterCompressorAttack);
				reader.exitTag("attack");
			}
			else if (!strcmp(tagName, "release")) {
				q31_t masterCompressorRelease = reader.readTagOrAttributeValueInt();
				compressor.setRelease(masterCompressorRelease);
				reader.exitTag("release");
			}
			else if (!strcmp(tagName, "thresh")) {
				q31_t masterCompressorThresh = reader.readTagOrAttributeValueInt();
				compressor.setThreshold(masterCompressorThresh);
				reader.exitTag("thresh");
			}
			else if (!strcmp(tagName, "ratio")) {
				q31_t masterCompressorRatio = reader.readTagOrAttributeValueInt();
				compressor.setRatio(masterCompressorRatio);
				reader.exitTag("ratio");
			}
			else if (!strcmp(tagName, "compHPF")) {
				q31_t masterCompressorSidechain = reader.readTagOrAttributeValueInt();
				compressor.setSidechain(masterCompressorSidechain);
				reader.exitTag("compHPF");
			}
			else if (!strcmp(tagName, "compBlend")) {
				q31_t masterCompressorBlend = reader.readTagOrAttributeValueInt();
				compressor.setBlend(masterCompressorBlend);
				reader.exitTag("compBlend");
			}
			else {
				reader.exitTag(tagName);
			}
		}
		reader.exitTag("audioCompressor", true);
	}
	// this is actually the sidechain but pre c1.1 songs save it as compressor
	else if (!strcmp(tagName, "compressor") || !strcmp(tagName, "sidechain")) { // Remember, Song doesn't use this
		// Set default values in case they are not configured
		const char* name = tagName;
		sidechain.syncType = SYNC_TYPE_EVEN;
		sidechain.syncLevel = SYNC_LEVEL_NONE;

		reader.match('{');
		while (*(tagName = reader.readNextTagOrAttributeName())) {
			if (!strcmp(tagName, "attack")) {
				sidechain.attack = reader.readTagOrAttributeValueInt();
				reader.exitTag("attack");
			}
			else if (!strcmp(tagName, "release")) {
				sidechain.release = reader.readTagOrAttributeValueInt();
				reader.exitTag("release");
			}
			else if (!strcmp(tagName, "syncType")) {
				sidechain.syncType = (SyncType)reader.readTagOrAttributeValueInt();
				reader.exitTag("syncType");
			}
			else if (!strcmp(tagName, "syncLevel")) {
				sidechain.syncLevel =
				    (SyncLevel)song->convertSyncLevelFromFileValueToInternalValue(reader.readTagOrAttributeValueInt());
				reader.exitTag("syncLevel");
			}
			else {
				reader.exitTag(tagName);
			}
		}
		reader.exitTag(name, true);
	}

	else if (!strcmp(tagName, "midiKnobs")) {
		reader.match('[');
		while (*(tagName = reader.readNextTagOrAttributeName())) {
			if (reader.match('{') && !strcmp(tagName, "midiKnob")) {

				MIDICable* cable = nullptr;
				uint8_t channel = 0;
				uint8_t cc_number = 0;
				bool relative = false;
				uint8_t p = params::GLOBAL_NONE;
				PatchSource s = PatchSource::NOT_AVAILABLE;
				PatchSource s2 = PatchSource::NOT_AVAILABLE;

				while (*(tagName = reader.readNextTagOrAttributeName())) {
					if (!strcmp(tagName, "device")) {
						cable = MIDIDeviceManager::readDeviceReferenceFromFile(reader);
					}
					else if (!strcmp(tagName, "channel")) {
						channel = reader.readTagOrAttributeValueInt();
					}
					else if (strcmp(tagName, "ccNumber") == 0) {
						cc_number = reader.readTagOrAttributeValueInt();
					}
					else if (!strcmp(tagName, "relative")) {
						relative = reader.readTagOrAttributeValueInt() != 0;
					}
					else if (!strcmp(tagName, "controlsParam")) {
						// if the unpatched kind for the current mod controllable is sound then we also want to check
						// against patched params. Otherwise skip them to avoid a bug from patched volume params having
						// the same name in files as unpatched global volumes
						p = params::fileStringToParam(unpatchedParamKind_, reader.readTagOrAttributeValue(),
						                              unpatchedParamKind_
						                                  == deluge::modulation::params::Kind::UNPATCHED_SOUND);
					}
					else if (!strcmp(tagName, "patchAmountFromSource")) {
						s = stringToSource(reader.readTagOrAttributeValue());
					}
					else if (!strcmp(tagName, "patchAmountFromSecondSource")) {
						s2 = stringToSource(reader.readTagOrAttributeValue());
					}
					reader.exitTag();
				}
				reader.match('}'); // close value object.
				reader.match('}'); // close box.

				if (p != params::GLOBAL_NONE && p != params::PLACEHOLDER_RANGE) {
					try {
						MIDIKnob& new_knob = midi_knobs.emplace_back();
						new_knob.midiInput.cable = cable;
						new_knob.midiInput.channelOrZone = channel;
						new_knob.midiInput.noteOrCC = cc_number;
						new_knob.relative = relative;

						if (s == PatchSource::NOT_AVAILABLE) {
							new_knob.paramDescriptor.setToHaveParamOnly(p);
						}
						else if (s2 == PatchSource::NOT_AVAILABLE) {
							new_knob.paramDescriptor.setToHaveParamAndSource(p, s);
						}
						else {
							new_knob.paramDescriptor.setToHaveParamAndTwoSources(p, s, s2);
						}
					} catch (deluge::exception e) {
						if (e == deluge::exception::BAD_ALLOC) {
							// If we run out of memory, we just ignore the knob
							// TODO(@stellar-aria): This is bad practice, we should handle this better, but it
							//  currently follows the previous implementation
						}
						else {
							throw e;
						}
					}
				}
			}
			reader.exitTag();
		}
		reader.match(']'); // close array.
		reader.exitTag("midiKnobs");
	}

	else {
		return Error::RESULT_TAG_UNUSED;
	}

	return Error::NONE;
}

const uint32_t stutterUIModes[] = {UI_MODE_CLIP_PRESSED_IN_SONG_VIEW, UI_MODE_HOLDING_ARRANGEMENT_ROW,
                                   UI_MODE_HOLDING_ARRANGEMENT_ROW_AUDITION, UI_MODE_AUDITIONING, 0};

void ModControllableAudio::beginStutter(ParamManagerForTimeline* paramManager) {
	if (!isUIModeWithinRange(stutterUIModes)) {
		return;
	}
	if (Error::NONE
	    == stutterer.beginStutter(
	        this, paramManager,
	        stutterConfig.useSongStutter ? currentSong->globalEffectable.stutterConfig : stutterConfig,
	        currentSong->getInputTickMagnitude(), playbackHandler.getTimePerInternalTickInverse())) {
		// Redraw the LEDs. Really only for quantized stutter, but doing it for unquantized won't hurt.
		view.notifyParamAutomationOccurred(paramManager);
		enterUIMode(UI_MODE_STUTTERING);
	}
}

void ModControllableAudio::processStutter(std::span<StereoSample> buffer, ParamManager* paramManager) {
	if (stutterer.isStuttering(this)) {
		stutterer.processStutter(buffer, paramManager, currentSong->getInputTickMagnitude(),
		                         playbackHandler.getTimePerInternalTickInverse());
	}
}

// paramManager is optional - if you don't send it, it won't restore the stutter rate and we won't redraw the LEDs
void ModControllableAudio::endStutter(ParamManagerForTimeline* paramManager) {
	stutterer.endStutter(paramManager);
	if (paramManager) {
		// Redraw the LEDs.
		view.notifyParamAutomationOccurred(paramManager);
	}
	exitUIMode(UI_MODE_STUTTERING);
}

void ModControllableAudio::switchDelayPingPong() {
	delay.pingPong = !delay.pingPong;
}

void ModControllableAudio::switchDelayAnalog() {
	delay.analog = !delay.analog;
}

char const* ModControllableAudio::getDelayTypeDisplayName() {
	switch (delay.analog) {
		using enum deluge::l10n::String;
	case 0:
		return l10n::get(STRING_FOR_DIGITAL_DELAY);
	default:
		return l10n::get(STRING_FOR_ANALOG_DELAY);
	}
}

void ModControllableAudio::switchDelaySyncType() {
	switch (delay.syncType) {
	case SYNC_TYPE_TRIPLET:
		delay.syncType = SYNC_TYPE_DOTTED;
		break;
	case SYNC_TYPE_DOTTED:
		delay.syncType = SYNC_TYPE_EVEN;
		break;

	default: // SYNC_TYPE_EVEN
		delay.syncType = SYNC_TYPE_TRIPLET;
		break;
	}
}

char const* ModControllableAudio::getDelaySyncTypeDisplayName() {
	switch (delay.syncType) {
	case SYNC_TYPE_TRIPLET:
		return "Triplet";
	case SYNC_TYPE_DOTTED:
		return "Dotted";
	default: // SYNC_TYPE_EVEN
		return "Even";
	}
}

void ModControllableAudio::switchDelaySyncLevel() {
	// Note: SYNC_LEVEL_NONE (value 0) can't be selected
	delay.syncLevel = (SyncLevel)((delay.syncLevel) % SyncLevel::SYNC_LEVEL_256TH + 1); // cycle from 1 to 9 (omit 0)
}

void ModControllableAudio::getDelaySyncLevelDisplayName(char* displayName) {
	// Note: SYNC_LEVEL_NONE (value 0) can't be selected
	delay.syncLevel = (SyncLevel)(delay.syncLevel % SyncLevel::SYNC_LEVEL_256TH); // cycle from 1 to 9 (omit 0)
	StringBuf buffer{shortStringBuffer, kShortStringBufferSize};
	currentSong->getNoteLengthName(buffer, (uint32_t)3 << (SYNC_LEVEL_256TH - delay.syncLevel));
	strncpy(displayName, buffer.data(), 29);
}

char const* ModControllableAudio::getFilterTypeDisplayName(FilterType currentFilterType) {
	using enum deluge::l10n::String;
	switch (currentFilterType) {
	case FilterType::LPF:
		return l10n::get(STRING_FOR_LPF);
	case FilterType::HPF:
		return l10n::get(STRING_FOR_HPF);
	case FilterType::EQ:
		return l10n::get(STRING_FOR_EQ);
	default:
		return l10n::get(STRING_FOR_NONE);
	}
}

void ModControllableAudio::switchLPFMode() {
	lpfMode = static_cast<FilterMode>((util::to_underlying(lpfMode) + 1) % kNumLPFModes);
	if (lpfMode == FilterMode::LPG && !offersLowpassGate()) { // only where there are voices to run it
		lpfMode = static_cast<FilterMode>(util::to_underlying(lpfMode) + 1);
	}
}

// for future use with FM
void ModControllableAudio::switchLPFModeWithOff() {
	lpfMode = static_cast<FilterMode>((util::to_underlying(lpfMode) + 1) % kNumLPFModes);
	switch (lpfMode) {
	case FilterMode::OFF:
		lpfMode = FilterMode::TRANSISTOR_12DB;
		break;
	case lastLpfMode:
		lpfMode = FilterMode::OFF;
		break;
	default:
		lpfMode = static_cast<FilterMode>((util::to_underlying(lpfMode) + 1));
	}
}

char const* ModControllableAudio::getFilterModeDisplayName(FilterType currentFilterType) {
	switch (currentFilterType) {
	case FilterType::LPF:
		return getLPFModeDisplayName();
	case FilterType::HPF:
		return getHPFModeDisplayName();
	default:
		return l10n::get(deluge::l10n::String::STRING_FOR_NONE);
	}
}

char const* ModControllableAudio::getLPFModeDisplayName() {

	using enum deluge::l10n::String;
	switch (lpfMode) {
	case FilterMode::TRANSISTOR_12DB:
		return l10n::get(STRING_FOR_12DB_LADDER);
	case FilterMode::TRANSISTOR_24DB:
		return l10n::get(STRING_FOR_24DB_LADDER);
	case FilterMode::TRANSISTOR_24DB_DRIVE:
		return l10n::get(STRING_FOR_DRIVE);
	case FilterMode::LPG:
		return l10n::get(STRING_FOR_LPG);
	case FilterMode::SVF_BAND:
		return l10n::get(STRING_FOR_SVF_BAND);
	case FilterMode::SVF_NOTCH:
		return l10n::get(STRING_FOR_SVF_NOTCH);
	default:
		return l10n::get(STRING_FOR_NONE);
	}
}

void ModControllableAudio::switchHPFMode() {
	// this works fine, the offset to the first hpf doesn't matter with the modulus
	hpfMode = static_cast<FilterMode>((util::to_underlying(hpfMode) + 1) % kNumHPFModes + kFirstHPFMode);
}

// for future use with FM
void ModControllableAudio::switchHPFModeWithOff() {
	switch (hpfMode) {
	case FilterMode::OFF:
		hpfMode = firstHPFMode;
		break;
	default:
		hpfMode = static_cast<FilterMode>((util::to_underlying(hpfMode) + 1));
	}
}

char const* ModControllableAudio::getHPFModeDisplayName() {
	using enum deluge::l10n::String;
	switch (hpfMode) {
	case FilterMode::HPLADDER:
		return l10n::get(STRING_FOR_HPLADDER);
	case FilterMode::SVF_BAND:
		return l10n::get(STRING_FOR_SVF_BAND);
	case FilterMode::SVF_NOTCH:
		return l10n::get(STRING_FOR_SVF_NOTCH);
	default:
		return l10n::get(STRING_FOR_NONE);
	}
}

// This can get called either for hibernation, or because drum now has no active noteRow
void ModControllableAudio::wontBeRenderedForAWhile() {
	delay.discardBuffers();
	endStutter(nullptr);
}

void ModControllableAudio::clearModFXMemory() {
	if (modFXType_ == ModFXType::GRAIN) {
		if (grainFX) { // Null if enableGrain()'s allocation failed
			grainFX->clearGrainFXBuffer();
		}
	}
	else if (modFXType_ == ModFXType::TRIO) {
		if (trioFX) {
			trioFX->reset();
		}
	}
	else if (modFXType_ != ModFXType::NONE) {
		modfx.resetMemory();
	}
}

int32_t ModControllableAudio::getSamplesUntilFXTailsEnd(ModFXType modFXType) const {
	if (modFXType == ModFXType::NONE && compressor.getThreshold() <= 0) {
		return 0;
	}
	int32_t modFXSamples = 0;
	switch (modFXType) {
	case ModFXType::NONE:
		break;
	case ModFXType::CHORUS:
		[[fallthrough]];
	case ModFXType::DIMENSION:
		modFXSamples = kModFXTailSamplesWithoutFeedback;
		break;
	case ModFXType::GRAIN:
		modFXSamples = (grainFX != nullptr) ? grainFX->getSamplesToShutdown() : 0;
		break;
	case ModFXType::TRIO:
		modFXSamples = (trioFX != nullptr) ? trioFX->getSamplesToShutdown() : 0;
		break;
	default:
		modFXSamples = kModFXTailSamplesWithFeedback;
	}
	return std::max(modFXSamples, static_cast<int32_t>(compressor.getReleaseMS() * 44));
}

bool ModControllableAudio::setModFXType(ModFXType newType) {
	// For us ModControllableAudios, this is really simple. Memory gets allocated in
	// GlobalEffectable::processFXForGlobalEffectable(). This function is overridden in Sound
	modFXType_ = newType;
	return true;
}

void ModControllableAudio::displayFilterSettings(bool on, FilterType currentFilterType) {
	if (display->haveOLED()) {
		if (on) {
			DEF_STACK_STRING_BUF(popupMsg, 40);
			popupMsg.append(getFilterTypeDisplayName(currentFilterType));
			if (currentFilterType != FilterType::EQ) {
				popupMsg.append("\n");
				popupMsg.append(getFilterModeDisplayName(currentFilterType));
			}
			display->popupText(popupMsg.c_str());
		}
		else {
			display->cancelPopup();
		}
	}
	else {
		if (on) {
			display->displayPopup(getFilterTypeDisplayName(currentFilterType));
		}
		else {
			display->displayPopup(getFilterModeDisplayName(currentFilterType));
		}
	}
}

void ModControllableAudio::displayDelaySettings(bool on) {
	if (display->haveOLED()) {
		if (on) {
			DEF_STACK_STRING_BUF(popupMsg, 100);
			if (runtimeFeatureSettings.get(RuntimeFeatureSettingType::AltGoldenKnobDelayParams)
			    == RuntimeFeatureStateToggle::On) {
				popupMsg.append("Type: ");
				popupMsg.append(getDelaySyncTypeDisplayName());

				popupMsg.append("\nSync: ");
				char displayName[30];
				getDelaySyncLevelDisplayName(displayName);
				popupMsg.append(displayName);
			}
			else {
				popupMsg.append("Ping pong: ");
				popupMsg.append(getDelayPingPongStatusDisplayName());
				popupMsg.append("\n");
				popupMsg.append(getDelayTypeDisplayName());
			}

			display->popupText(popupMsg.c_str());
		}
		else {
			display->cancelPopup();
		}
	}
	else {
		if (runtimeFeatureSettings.get(RuntimeFeatureSettingType::AltGoldenKnobDelayParams)
		    == RuntimeFeatureStateToggle::On) {
			if (on) {
				display->displayPopup(getDelaySyncTypeDisplayName());
			}
			else {
				char displayName[30];
				getDelaySyncLevelDisplayName(displayName);
				display->displayPopup(displayName);
			}
		}
		else {
			if (on) {
				display->displayPopup(getDelayPingPongStatusDisplayName());
			}
			else {
				display->displayPopup(getDelayTypeDisplayName());
			}
		}
	}
}

char const* ModControllableAudio::getDelayPingPongStatusDisplayName() {
	using enum deluge::l10n::String;
	switch (delay.pingPong) {
	case 0:
		return l10n::get(STRING_FOR_DISABLED);
	default:
		return l10n::get(STRING_FOR_ENABLED);
	}
}

void ModControllableAudio::displaySidechainAndReverbSettings(bool on) {
	// Sidechain
	if (display->haveOLED()) {
		if (on) {
			DEF_STACK_STRING_BUF(popupMsg, 100);
			// Sidechain
			popupMsg.append("Sidechain: ");
			popupMsg.append(getSidechainDisplayName());

			popupMsg.append("\n");

			// Reverb
			popupMsg.append(view.getReverbPresetDisplayName(view.getCurrentReverbPreset()));

			display->popupText(popupMsg.c_str());
		}
		else {
			display->cancelPopup();
		}
	}
	else {
		if (on) {
			display->displayPopup(getSidechainDisplayName());
		}
		else {
			display->displayPopup(view.getReverbPresetDisplayName(view.getCurrentReverbPreset()));
		}
	}
}

char const* ModControllableAudio::getSidechainDisplayName() {
	int32_t insideWorldTickMagnitude;
	if (currentSong) { // Bit of a hack just referring to currentSong in here...
		insideWorldTickMagnitude =
		    (currentSong->insideWorldTickMagnitude + currentSong->insideWorldTickMagnitudeOffsetFromBPM);
	}
	else {
		insideWorldTickMagnitude = FlashStorage::defaultMagnitude;
	}
	using enum deluge::l10n::String;
	if (sidechain.syncLevel == (SyncLevel)(7 - insideWorldTickMagnitude)) {
		return l10n::get(STRING_FOR_SLOW);
	}
	else {
		return l10n::get(STRING_FOR_FAST);
	}
}

/// displays names of parameters assigned to gold knobs
void ModControllableAudio::displayOtherModKnobSettings(uint8_t whichModButton, bool on) {
	// the code below handles displaying parameter names on OLED and 7SEG

	/* logic for OLED:
	- it will display parameter names when you are holding down the mod button
	- it will display the parameter name assigned to the top and bottom gold knob
	- e.g. Volume
	       Pan
	*/

	/* logic for 7SEG:
	- while holding down mod button: display parameter assigned to top gold knob
	- after mod button is released: display parameter assigned to bottom gold knob
	*/

	DEF_STACK_STRING_BUF(popupMsg, 100);
	// if we have an OLED display
	// or a 7SEG display and mod button is pressed
	// then we will display the top gold knob parameter
	if (display->haveOLED() || on) {
		char parameterName[30];
		view.getParameterNameFromModEncoder(1, parameterName);
		popupMsg.append(parameterName);
	}
	// in the song context,
	// the bottom knob for modButton 6 (stutter) doesn't have a parameter
	if (!((whichModButton == 6) && (!view.isClipContext()))) {
		// if we have an OLED display, we want to add a new line so we can
		// display the bottom gold knob param below the top gold knob param
		if (display->haveOLED()) {
			popupMsg.append("\n");
		}
		// if we have an OLED display
		// or a 7SEG display and mod button is released
		// then we will display the bottom gold knob parameter
		// on OLED bottom gold knob param is rendered below the top gold knob param
		if (display->haveOLED() || !on) {

			char parameterName[30];
			view.getParameterNameFromModEncoder(0, parameterName);
			popupMsg.append(parameterName);
		}
	}
	// if we have OLED, a pop up is shown while we are holding down mod button
	// pop-up is removed after we release the mod button
	if (display->haveOLED()) {
		if (on) {
			display->popupText(popupMsg.c_str());
		}
		else {
			display->cancelPopup();
		}
	}
	// if we have 7SEG, we display a temporary popup whenever mod button is pressed
	// and when it is released
	else {
		display->displayPopup(popupMsg.c_str());
	}
}
bool ModControllableAudio::enableGrain() {

	if (grainFX == nullptr) {
		void* grainMemory = GeneralMemoryAllocator::get().allocMaxSpeed(sizeof(GranularProcessor));
		if (grainMemory) {
			grainFX = new (grainMemory) GranularProcessor;
			return true;
		}
	}
	else {
		grainFX->clearGrainFXBuffer();
		return false;
	}
	return false;
}
bool ModControllableAudio::enableTrio() {
	if (trioFX != nullptr) {
		trioFX->reset();
		return true;
	}
	void* memory = GeneralMemoryAllocator::get().allocMaxSpeed(sizeof(TrioFX));
	if (memory == nullptr) {
		return false;
	}
	trioFX = new (memory) TrioFX;
	return true;
}

void ModControllableAudio::disableTrio() {
	delete trioFX;
	trioFX = nullptr;
}

void ModControllableAudio::disableGrain() {
	// grainFX is lazily allocated (null until GRAIN mod-FX is first used), but this is called whenever
	// mod-FX is *not* grain — so null is the common case. Guard it like every other grainFX access.
	if (grainFX) {
		grainFX->startSkippingRendering();
	}
}
