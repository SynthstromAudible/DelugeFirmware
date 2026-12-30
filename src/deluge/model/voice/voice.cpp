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

#include "model/voice/voice.h"
#include "arm_neon_shim.h"
#include "definitions_cxx.hpp"
#include "dsp/dx/engine.h"
#include "dsp/filter/filter_set.h"
#include "dsp/oscillators/sine_osc.h"
#include "dsp/stereo_pan.h"
#include "dsp/timestretch/time_stretcher.h"
#include "dsp/util.hpp"
#include "dsp/voice_output.h"
#include "gui/waveform/waveform_renderer.h"
#include "io/debug/log.h"
#include "memory/general_memory_allocator.h"
#include "model/clip/instrument_clip.h"
#include "model/model_stack.h"
#include "model/sample/sample.h"
#include "model/sample/sample_cache.h"
#include "model/sample/sample_holder_for_voice.h"
#include "model/settings/runtime_feature_settings.h"
#include "model/song/song.h"
#include "model/voice/voice_note_locks_inline.h"
#include "model/voice/voice_sample.h"
#include "modulation/params/param_set.h"
#include "modulation/patch/patch_cable_set.h"
#include "playback/playback_handler.h"
#include "processing/engines/audio_engine.h"
#include "processing/live/live_pitch_shifter.h"
#include "processing/render_wave.h"
#include "processing/sound/sound.h"
#include "processing/sound/synth_mode_traits.h"
#include "storage/audio/audio_file_manager.h"
#include "storage/cluster/cluster.h"
#include "storage/flash_storage.h"
#include "storage/multi_range/multisample_range.h"
#include "storage/storage_manager.h"
#include "storage/wave_table/wave_table.h"
#include "util/fast_divide.h"

#include "dsp/oscillators/basic_waves.h"
#include "dsp/oscillators/oscillator.h"
#include "util/misc.h"
#include <algorithm>
#include <cstring>
#include <new>
#include <utility>

extern "C" {
#include "RZA1/mtu/mtu.h"
#include "drivers/ssi/ssi.h"
}

using namespace deluge;
namespace params = deluge::modulation::params;

PLACE_INTERNAL_FRUNK int32_t spareRenderingBuffer[4][SSI_TX_BUFFER_NUM_SAMPLES]
    __attribute__((aligned(CACHE_LINE_SIZE)));

namespace {

/// The smooth saturation (dsp/smooth_distortion.h), in place on a voice's buffer of `channels` interleaved,
/// Not inlined to keep it out of Voice::render's register pressure
[[gnu::noinline]] void saturateSmoothly(const Sound& sound, int32_t* buffer, size_t frames, size_t channels,
                                        bool withAmplitude, int32_t amplitude, int32_t increment) {
	namespace saturation = dsp::smooth::saturation;
	const saturation::Coefficients from = sound.saturationRamp.from();
	const saturation::Coefficients to = sound.saturationRamp.to();
	if (withAmplitude) {
		saturation::process<true>(buffer, frames, channels, from, to, static_cast<float>(amplitude) * 0x1p-31f,
		                          static_cast<float>(increment) * 0x1p-31f);
	}
	else {
		saturation::process<false>(buffer, frames, channels, from, to);
	}
}

/// Voice::render's output loop with a lowpass gate in it (dsp/filter/lpg.h), mono: per sample the gate's two stages,
/// the level ramp (the gate's level) and the add into the sound's buffer, mono, stereo or panned. The variant is picked
/// here once per block rather than tested a sample. (A sound that clips runs the gate in place instead, and then its
/// usual clipping loops.)
/// Not inlined into Voice::render, whose register pressure would put the loop's ramps on the stack, and without SLP
/// vectorisation, which turns a stereo add of one sample into a core-to-NEON vdup and a vadd (llvm-mca, A9: the mono
/// to stereo loop 27 cycles a sample with both, ~10 without).
#define LPG_OUTPUT_LOOP [[gnu::noinline]] __attribute__((optimize("no-tree-slp-vectorize")))
LPG_OUTPUT_LOOP void renderLPGMono(const int32_t* in, const int32_t* end, int32_t* out, dsp::filter::lpg::Running& lpg,
                                   int32_t level, int32_t increment, bool stereoOut, bool panning, int32_t amplitudeL,
                                   int32_t amplitudeR) {
	namespace lpgk = dsp::filter::lpg;
	if (!stereoOut) {
		lpgk::renderMonoOutput(in, end, lpg, level, increment, [&](q31_t sample) { *out++ += sample; });
	}
	else if (panning) {
		auto* stereo = reinterpret_cast<StereoSample*>(out);
		lpgk::renderMonoOutput(in, end, lpg, level, increment,
		                       [&](q31_t sample) { (stereo++)->addPannedMono(sample, amplitudeL, amplitudeR); });
	}
	else {
		auto* stereo = reinterpret_cast<StereoSample*>(out);
		lpgk::renderMonoOutput(in, end, lpg, level, increment, [&](q31_t sample) { (stereo++)->addMono(sample); });
	}
}

/// The same for a stereo buffer (stereo unison), panned or not
LPG_OUTPUT_LOOP void renderLPGStereo(const int32_t* in, const int32_t* end, StereoSample* out,
                                     dsp::filter::lpg::Running& lpg, int32_t level, int32_t increment, bool panning,
                                     int32_t amplitudeL, int32_t amplitudeR) {
	namespace lpgk = dsp::filter::lpg;
	if (panning) {
		lpgk::renderStereoOutput(in, end, lpg, level, increment,
		                         [&](q31_t l, q31_t r) { (out++)->addPannedStereo(l, r, amplitudeL, amplitudeR); });
	}
	else {
		lpgk::renderStereoOutput(in, end, lpg, level, increment, [&](q31_t l, q31_t r) { (out++)->addStereo(l, r); });
	}
}

#undef LPG_OUTPUT_LOOP

} // namespace

// Hopefully I could make this use the spareRenderingBuffer instead...

const Patcher::Config kPatcherConfigForVoice = {
    .firstParam = 0,
    .firstNonVolumeParam = params::FIRST_LOCAL_NON_VOLUME,
    .firstHybridParam = params::FIRST_LOCAL__HYBRID,
    .firstExpParam = params::FIRST_LOCAL_EXP,
    .endParams = params::FIRST_GLOBAL,
    .globality = GLOBALITY_LOCAL,
};

int32_t Voice::combineExpressionValues(const Sound& sound, int32_t expressionDimension) const {
	int32_t synthLevelValue = sound.monophonicExpressionValues[expressionDimension];
	int32_t voiceLevelValue = this->localExpressionSourceValuesBeforeSmoothing[expressionDimension];
	int32_t combinedValue = (synthLevelValue >> 1) + (voiceLevelValue >> 1);
	return lshiftAndSaturate<1>(combinedValue);
}

Voice::Voice(Sound& sound) : patcher(kPatcherConfigForVoice, sourceValues, paramFinalValues, &noteLocks), sound{sound} {
}

// Unusually, modelStack may be supplied as NULL, because when unassigning all voices e.g. on song swap, we won't have
// it. You'll normally want to call audioDriver.voiceUnassigned() after this.
void Voice::setAsUnassigned(ModelStackWithSoundFlags* modelStack, bool deletingSong) {

	unassignStuff(deletingSong);
	delete_this_voice_ = true;
	if (!deletingSong) {
		this->sound.voiceUnassigned(modelStack);
	}
}

void Voice::unassignStuff(bool deletingSong) {
	for (int32_t s = 0; s < kNumSources; s++) {
		for (int32_t u = 0; u < this->sound.numUnison; u++) {
			unisonParts[u].sources[s].unassign(deletingSong);
		}
	}
}

uint32_t lastSoundOrder = 0;

// Returns false if fail and we need to unassign again
bool Voice::noteOn(ModelStackWithSoundFlags* modelStack, int32_t newNoteCodeBeforeArpeggiation,
                   int32_t newNoteCodeAfterArpeggiation, uint8_t velocity, uint32_t newSampleSyncLength,
                   int32_t ticksLate, uint32_t samplesLate, bool resetEnvelopes, int32_t newFromMIDIChannel,
                   const int16_t* mpeValues, bool noteMightBeConstant) {

	GeneralMemoryAllocator::get().checkStack("Voice::noteOn");

	inputCharacteristics[util::to_underlying(MIDICharacteristic::NOTE)] = newNoteCodeBeforeArpeggiation;
	inputCharacteristics[util::to_underlying(MIDICharacteristic::CHANNEL)] = newFromMIDIChannel;
	noteCodeAfterArpeggiation = newNoteCodeAfterArpeggiation;
	orderSounded = lastSoundOrder++;
	overrideAmplitudeEnvelopeReleaseRate = 0;

	if (newNoteCodeAfterArpeggiation >= 128) {
		sourceValues[util::to_underlying(PatchSource::NOTE)] = 2147483647;
	}
	else if (newNoteCodeAfterArpeggiation <= 0) {
		sourceValues[util::to_underlying(PatchSource::NOTE)] = -2147483648;
	}
	else {
		sourceValues[util::to_underlying(PatchSource::NOTE)] = ((int32_t)newNoteCodeAfterArpeggiation - 64) * 33554432;
	}

	ParamManagerForTimeline* paramManager = (ParamManagerForTimeline*)modelStack->paramManager;
	Sound& sound = *static_cast<Sound*>(modelStack->modControllable);

	// The sequencer leaves the note's parameter locks pending around the note-on
	if (noteLocks.takePending()) [[unlikely]] {
		sound.voicesMayHaveNoteLocks = true;
	}

	// Setup "half-baked" envelope output values. These need to exist before we do the initial patching below - and it's
	// only after that that we can render the "actual" envelope output values, taking their own input patching into
	// account.
	for (int32_t e = 0; e < kNumEnvelopes; e++) {

		// If no attack-stage...
		if (noteLocks.get(params::LOCAL_ENV_0_ATTACK + e)
		        .value_or(paramManager->getPatchedValueForRender(params::LOCAL_ENV_0_ATTACK + e))
		    == INT32_MIN) {
			envelopes[e].lastValue = 1.f;
		}

		// Otherwise...
		else {
			envelopes[e].lastValue = 0.f;
		}
	}

	// Setup and render local LFO
	lfo2.setLocalInitialPhase(sound.lfoConfig[LFO2_ID]);
	sourceValues[util::to_underlying(PatchSource::LFO_LOCAL_1)] = lfo2.render(0, sound.lfoConfig[LFO2_ID], 0);
	lfo4.setLocalInitialPhase(sound.lfoConfig[LFO4_ID]);
	sourceValues[util::to_underlying(PatchSource::LFO_LOCAL_2)] = lfo4.render(0, sound.lfoConfig[LFO4_ID], 0);

	// Setup some sources which won't change for the duration of this note
	sourceValues[util::to_underlying(PatchSource::VELOCITY)] =
	    (velocity == 128) ? 2147483647 : ((int32_t)velocity - 64) * 33554432;

	// "Random" source
	sourceValues[util::to_underlying(PatchSource::RANDOM)] = getNoise();

	for (int32_t m = 0; m < kNumExpressionDimensions; m++) {
		localExpressionSourceValuesBeforeSmoothing[m] = mpeValues[m] << 16;
		sourceValues[util::to_underlying(PatchSource::X) + m] = combineExpressionValues(sound, m);
	}

	// A new note may ring out, even on a voice reused from one that was cut short
	filterSet.lpg().allowTail();

	if (resetEnvelopes) {
		sourceAmplitudesLastTime.fill(0);
		modulatorAmplitudeLastTime.fill(0);
		overallOscAmplitudeLastTime = 0;
		doneFirstRender = false;
		filterSet.reset();

		lastSaturationTanHWorkingValue[0] = 2147483648;
		lastSaturationTanHWorkingValue[1] = 2147483648;
	}

	// Porta
	if (sound.polyphonic != PolyphonyMode::LEGATO
	    && paramManager->getUnpatchedValueForRender(params::UNPATCHED_PORTAMENTO) != -2147483648
	    && sound.lastNoteCode != -2147483648) [[unlikely]] {
		setupPorta(sound);
	}

	else {
		portaEnvelopePos = 0xFFFFFFFF; // No porta
	}

	// Patch all sources to exclusive params, to give them an initial value. Exclusive params (params with just 1
	// source) aren't continuously recalculated, so they need that initial value. Remember, calculating that initial
	// value also takes into account the "preset value". This probably isn't strictly necessary for sources which we
	// know will be constantly changing, because that would make patching constantly calculate too. But that's only
	// really the envelopes, plus the LFOs (just the local one?) if they're not square
	for (int32_t s = 0; s < util::to_underlying(kFirstLocalSource); s++) {
		sourceValues[s] = sound.globalSourceValues[s];
	}
	patcher.performInitialPatching(sound, *paramManager, &sound.unpatchedVoiceValues);

	// Setup and render envelopes - again. Because they're local params (since mid-late 2017), we really need to render
	// them *after* initial patching is performed.
	for (int32_t e = 0; e < kNumEnvelopes; e++) {
		sourceValues[util::to_underlying(PatchSource::ENVELOPE_0) + e] = envelopes[e].noteOn(e, &sound, this);
	}
	envelopesNeedPatching = true;

	if (resetEnvelopes) {
		for (int32_t s = 0; s < kNumSources; s++) {
			sourceWaveIndexesLastTime[s] = paramFinalValues[params::LOCAL_OSC_A_WAVE_INDEX + s];
		}
	}

	// Make all VoiceUnisonPartSources "active" by default
	for (int32_t s = 0; s < kNumSources; s++) {

		// Various stuff in this block is only relevant for OscType::SAMPLE, but no real harm in it just happening in
		// other cases.
		guides[s].audioFileHolder = nullptr;

		bool sourceEverActive = noteLocks.sourceEverActive(modelStack, s);
		if (sourceEverActive) [[likely]] {
			guides[s].noteOffReceived = false;
			guides[s].sequenceSyncLengthTicks = 0; // That's the default - may get overwritten below

			if (synth_mode::mayHaveResourceOscillators(sound.synthMode)
			    && (sound.sources[s].oscType == OscType::SAMPLE || sound.sources[s].oscType == OscType::WAVETABLE)) {

				// Set up MultiRange
				MultiRange* range = sound.sources[s].getRange(noteCodeAfterArpeggiation + sound.transpose);
				if (!range) { // There could be no Range for a SAMPLE or WAVETABLE Source that just hasn't had a file
					          // loaded, like how OSC2 very often would be sitting
					goto gotInactive;
				}

				AudioFileHolder* holder = range->getAudioFileHolder();
				// hasMultisampleRanges(), not oscType: setOscType() only re-types the ranges array when
				// moving to or from SAMPLE/WAVETABLE, so the mode can say SAMPLE while the array still
				// holds elements of the other shape - and rrCount/alternates overlap the wavetable
				// holder, so reading them off the wrong type gives garbage. Every other site that
				// touches round-robin fields already checks this way.
				if (sound.sources[s].hasMultisampleRanges()) {
					MultisampleRange* sampleRange = (MultisampleRange*)range;
					SampleHolderForVoice* resolvedHolder;
					if (noteMightBeConstant && sampleRange->rrCount > 0) {
						// Don't advance the round-robin index for note continuations (drone-note wraps,
						// resume retriggers). Use whatever slot was last resolved.
						resolvedHolder = sampleRange->getVariantHolder(sampleRange->lastResolvedSlotIndex);
						if (resolvedHolder == nullptr) {
							resolvedHolder = &sampleRange->sampleHolder;
						}
					}
					else {
						resolvedHolder = sampleRange->resolveVariant(velocity);
					}
					holder = static_cast<AudioFileHolder*>(resolvedHolder);
				}
				// Only actually set the Range as ours if it has an AudioFile - so that we'll always know that any
				// VoiceSource's range definitely has a sample
				if (!holder || !holder->audioFile) {
					goto gotInactive;
				}

				guides[s].audioFileHolder = holder;

				if (sound.sources[s].oscType == OscType::SAMPLE) {

					if (sound.sources[s].repeatMode == SampleRepeatMode::STRETCH) {
						guides[s].sequenceSyncLengthTicks = newSampleSyncLength;
						guides[s].sequenceSyncStartedAtTick =
						    playbackHandler.lastSwungTickActioned
						    - ticksLate; // No harm setting this even if it's not valid or needed.
						                 // And yes, this is supposed to use lastSwungTickActioned, not
						                 // getActualSwungTickCount(). ticksLate is relative to that.
					}
				}
			}
		}
		else {
gotInactive:
			if (synth_mode::requiresBothSources(sound.synthMode)) {
				return false;
			}
			sourceEverActive = false;
		}

activenessDetermined:
		for (int32_t u = 0; u < sound.numUnison; u++) {
			unisonParts[u].sources[s].active = sourceEverActive;
		}
	}

	calculatePhaseIncrements(modelStack);

	for (int32_t s = 0; s < kNumSources; s++) {

		bool sourceEverActive = noteLocks.sourceEverActive(modelStack, s);

		if (!sourceEverActive) [[unlikely]] {
			continue;
		}

		Source* source = &sound.sources[s];

		// FM overrides osc type to always be sines
		OscType oscType;
		if (!synth_mode::oscTypeApplies(sound.synthMode)) {
			oscType = OscType::SINE;
		}
		else {
			oscType = source->oscType;
		}

		// int32_t samplesLateHere = samplesLate; // Make our own copy of this - we're going to deactivate it if we're
		// in STRETCH mode, cos that works differently

		if (oscType == OscType::SAMPLE && guides[s].audioFileHolder) {
			source->sampleControls.invertReversed = sound.invertReversed; // Copy the temporary flag from the sound
			guides[s].setupPlaybackBounds(source->sampleControls.isCurrentlyReversed());
			// Unison parts would each need to bounce at their own moment, but they share this guide, so ping-pong
			// only bounces with one of them. With more, it just loops
			guides[s].pingpongAllowed = source->repeatMode == SampleRepeatMode::PINGPONG && sound.numUnison == 1;

			// if (source->repeatMode == SampleRepeatMode::STRETCH) samplesLateHere = 0;
		}

		for (int32_t u = 0; u < sound.numUnison; u++) {

			// Check that we already marked this unison-part-source as active. Among other things, this ensures that if
			// the osc is set to SAMPLE, there actually is a sample loaded.
			if (unisonParts[u].sources[s].active) {
				bool success =
				    unisonParts[u].sources[s].noteOn(this, source, &guides[s], samplesLate, sound.oscRetriggerPhase[s],
				                                     resetEnvelopes, sound.synthMode, velocity);
				if (!success) [[unlikely]] {
					return false; // This shouldn't really ever happen I don't think really...
				}
			}
		}
	}

	if (synth_mode::hasModulators(sound.synthMode)) {
		uint32_t initialPhase = getOscInitialPhaseForZero(OscType::SINE);
		for (int32_t u = 0; u < sound.numUnison; u++) {
			for (int32_t m = 0; m < kNumModulators; m++) {
				if (sound.modulatorRetriggerPhase[m] != 0xFFFFFFFF) {
					unisonParts[u].modulatorPhase[m] = initialPhase + sound.modulatorRetriggerPhase[m];
				}
				if (resetEnvelopes) {
					unisonParts[u].modulatorFeedback[m] = 0;
				}
			}
		}
	}

	// Take the part and the lines this note's strings need now. Rendering takes one more line only if a held source's
	// string comes into use (PhysicalVoiceMemory::selectString()). This must come after source activity and base pitch
	// are known: the requests read source.active and phaseIncrementStoredValue.
	if (synth_mode::usesPhysicalModels(sound.synthMode)) {
		physical_.prepare(physicalSourceRequests(sound, unisonParts[0]));
		if (resetEnvelopes) {
			physical_.retrigger();
		}
	}

	// The Keos engine's voice: re-arm it for this note, master transpose and all. The engine's own envelopes run
	// neutral (the Deluge's envelope 0 gates the amplitude), so there's no note-off hook to match yet
	if (synth_mode::usesKeosModels(sound.synthMode)) {
		keosNoteOn(newNoteCodeAfterArpeggiation + sound.transpose, velocity);
	}

	// The virtual analog units, from the phases worked out above: a fresh voice's start clean, a reused one's run on
	// unless retriggered
	if (synth_mode::usesAnalogOscillators(sound.synthMode)) {
		using deluge::dsp::fixed::analog::UnitState;
		for (int32_t u = 0; u < sound.numUnison; u++) {
			for (int32_t s = 0; s < kNumSources; s++) {
				deluge::dsp::AnalogUnits& units = unisonParts[u].sources[s].oscAux.analog;
				const uint32_t oscPhase = unisonParts[u].sources[s].oscPos;
				uint32_t warperPhase = unisonParts[u].modulatorPhase[s];
				if (sound.analogWarpTypes[s] == AnalogWarpType::PHASE_DISTORTION
				    && sound.modulatorRetriggerPhase[s] != 0xFFFFFFFF) {
					// Its bends go by where the oscillator is, which may be running on
					const bool startsHere = resetEnvelopes || sound.oscRetriggerPhase[s] != 0xFFFFFFFF;
					warperPhase = bendsInStep(startsHere ? oscPhase : units.oscillator.phase,
					                          warpRatioHundredths(sound.analogWarpRatios[s],
					                                              sound.modulatorTranspose[s], sound.modulatorCents[s]),
					                          paramFinalValues[params::LOCAL_MODULATOR_0_PITCH_ADJUST + s],
					                          sound.modulatorRetriggerPhase[s]);
				}
				if (resetEnvelopes) {
					units = {.oscillator = UnitState::starting_at(oscPhase),
					         .warper = UnitState::starting_at(warperPhase)};
					continue;
				}
				if (sound.oscRetriggerPhase[s] != 0xFFFFFFFF) {
					units.oscillator.phase = units.oscillator.read_phase = oscPhase;
				}
				if (sound.modulatorRetriggerPhase[s] != 0xFFFFFFFF) {
					units.warper.phase = units.warper.read_phase = warperPhase;
				}
			}
		}
	}

	previouslyIgnoredNoteOff = false;
	sustainDeferredNoteOff = false;
	expressionSourcesCurrentlySmoothing.reset();
	filterGainLastTime = 0;

	return true;
}

void Voice::expressionEventImmediate(const Sound& sound, int32_t voiceLevelValue, int32_t s) {
	int32_t expressionDimension = s - util::to_underlying(PatchSource::X);
	localExpressionSourceValuesBeforeSmoothing[expressionDimension] = voiceLevelValue;
	expressionSourcesFinalValueChanged[expressionDimension] = true;

	sourceValues[s] = combineExpressionValues(sound, expressionDimension);
}

void Voice::expressionEventSmooth(int32_t newValue, int32_t s) {
	int32_t expressionDimension = s - util::to_underlying(PatchSource::X);
	localExpressionSourceValuesBeforeSmoothing[expressionDimension] = newValue;
	expressionSourcesCurrentlySmoothing[expressionDimension] = true;
}

void Voice::changeNoteCode(ModelStackWithSoundFlags* modelStack, int32_t newNoteCodeBeforeArpeggiation,
                           int32_t newNoteCodeAfterArpeggiation, int32_t newInputMIDIChannel,
                           const int16_t* newMPEValues) {
	inputCharacteristics[util::to_underlying(MIDICharacteristic::NOTE)] = newNoteCodeBeforeArpeggiation;
	inputCharacteristics[util::to_underlying(MIDICharacteristic::CHANNEL)] = newInputMIDIChannel;
	noteCodeAfterArpeggiation = newNoteCodeAfterArpeggiation;

	// We definitely want to go to these values smoothly. Probably wish it was even smoother... Actually nah this sounds
	// / feels great!
	for (int32_t m = 0; m < kNumExpressionDimensions; m++) {
		localExpressionSourceValuesBeforeSmoothing[m] = newMPEValues[m] << 16;
		// TODO: what if there's just channel aftertouch, and it's still held down...
	}
	expressionSourcesCurrentlySmoothing = 0b111;

	ParamManagerForTimeline* paramManager = (ParamManagerForTimeline*)modelStack->paramManager;
	Sound& sound = *static_cast<Sound*>(modelStack->modControllable);

	if (paramManager->getUnpatchedValueForRender(params::UNPATCHED_PORTAMENTO) != -2147483648) {
		setupPorta(sound);
	}

	calculatePhaseIncrements(modelStack);
}

void Voice::setupPorta(const Sound& sound) {
	portaEnvelopePos = 0;
	int32_t semitoneAdjustment = sound.lastNoteCode - noteCodeAfterArpeggiation;

	// Two notes can be more than 120 semitones apart, and a signed % would then give a negative table index. The
	// unsigned form (as in calculatePhaseIncrements()) gives the same result for everything else.
	int32_t noteWithinOctave = (uint16_t)(semitoneAdjustment + 240) % 12;
	int32_t octave = (uint16_t)(semitoneAdjustment + 240) / 12 - 10;

	int32_t phaseIncrement = noteIntervalTable[noteWithinOctave];

	int32_t shiftRightAmount = 16 - octave;
	if (shiftRightAmount >= 0) {
		phaseIncrement >>= shiftRightAmount;
	}
	else {
		phaseIncrement = 2147483647;
	}

	portaEnvelopeMaxAmplitude = phaseIncrement - kMaxSampleValue;
}

void Voice::randomizeOscPhases(const Sound& sound) {
	for (int32_t u = 0; u < sound.numUnison; u++) {
		for (int32_t s = 0; s < kNumSources; s++) {
			unisonParts[u].sources[s].oscPos = getNoise();
			// Otherwise every note's side saws would start from the same place and sweep the same way
			if (sound.sources[s].oscType == OscType::SUPERSAW && !synth_mode::usesAnalogOscillators(sound.synthMode)) {
				for (uint32_t& phase : unisonParts[u].sources[s].oscAux.supersawPhases) {
					phase = getNoise();
				}
			}
			// TODO: we should do sample play pos, too
		}
		if (synth_mode::hasModulators(sound.synthMode)) {
			for (int32_t m = 0; m < kNumModulators; m++) {
				unisonParts[u].modulatorPhase[m] = getNoise();
			}
		}
	}
}

// Can accept NULL paramManager
void Voice::calculatePhaseIncrements(ModelStackWithSoundFlags* modelStack) {

	ParamManagerForTimeline* paramManager = (ParamManagerForTimeline*)modelStack->paramManager;
	Sound& sound = *static_cast<Sound*>(modelStack->modControllable);

	int32_t noteCodeWithMasterTranspose = noteCodeAfterArpeggiation + sound.transpose;

	// A physical source's pitch is worked out whether its exciter's part of the note or not: a resonator the routing
	// feeds from elsewhere (physicalResonatorNeeded()) renders at it, from the note's start or from a routing change
	// while it's held. The source stays inactive. Too high, its pitch is 0, which renders nothing
	const bool physical = synth_mode::usesPhysicalModels(sound.synthMode);

	for (int32_t s = 0; s < kNumSources; s++) {

		const bool everActive = noteLocks.sourceEverActive(modelStack, s);
		if (!everActive && !physical) { // Sets all unison parts inactive by default

makeInactive: // Frequency too high to render! (Higher than 22.05kHz)
			for (int32_t u = 0; u < sound.numUnison; u++) {
				unisonParts[u].sources[s].active = false;
				if (physical) {
					unisonParts[u].sources[s].phaseIncrementStoredValue = 0;
				}
			}
			continue;
		}
		if (!everActive) {
			for (int32_t u = 0; u < sound.numUnison; u++) {
				unisonParts[u].sources[s].active = false; // its resonator alone, if anything
			}
		}

		Source* source = &sound.sources[s];

		int32_t oscillatorTranspose;
		if (source->oscType == OscType::SAMPLE && guides[s].audioFileHolder) { // Do not do this for WaveTables
			oscillatorTranspose = ((SampleHolderForVoice*)guides[s].audioFileHolder)->transpose;
		}
		else {
			oscillatorTranspose = source->transpose;
		}

		int32_t transposedNoteCode = noteCodeWithMasterTranspose + oscillatorTranspose;

		uint32_t phaseIncrement;

		// Sample-osc
		if (synth_mode::mayHaveResourceOscillators(sound.synthMode)
		    && (source->oscType == OscType::SAMPLE || source->oscType == OscType::INPUT_L
		        || source->oscType == OscType::INPUT_R || source->oscType == OscType::INPUT_STEREO)) {

			int32_t pitchAdjustNeutralValue;
			// A SAMPLE source can have no holder (it was off at note-on, or its range has no file) - see above
			if (source->oscType == OscType::SAMPLE && guides[s].audioFileHolder) {
				pitchAdjustNeutralValue = ((SampleHolder*)guides[s].audioFileHolder)->neutralPhaseIncrement;
			}
			else {
				pitchAdjustNeutralValue = kMaxSampleValue;
			}

			int32_t noteWithinOctave = (uint16_t)(transposedNoteCode + 240) % 12;
			int32_t octave = (uint16_t)(transposedNoteCode + 120) / 12;

			phaseIncrement = multiply_32x32_rshift32(noteIntervalTable[noteWithinOctave], pitchAdjustNeutralValue);

			int32_t shiftRightAmount = 13 - octave;

			// If shifting right...
			if (shiftRightAmount >= 0) {
				phaseIncrement >>= shiftRightAmount;
			}

			// If shifting left...
			else {
				int32_t shiftLeftAmount = 0 - shiftRightAmount;

				// If frequency would end up too high...
				// (which means one semitone below the limit, because osc-cent + unison could push it up a semitone)
				if (phaseIncrement >= (2026954652 >> shiftLeftAmount)) {
					goto makeInactive;
				}

				// Or if it's fine...
				else {
					phaseIncrement <<= (shiftLeftAmount);
				}
			}
		}

		// Regular wave osc
		else {
			int32_t noteWithinOctave = (uint16_t)(transposedNoteCode + 240 - 4) % 12;
			int32_t octave = (transposedNoteCode + 120 - 4) / 12;

			int32_t shiftRightAmount = 20 - octave;
			if (shiftRightAmount >= 0) {
				phaseIncrement = noteFrequencyTable[noteWithinOctave] >> shiftRightAmount;
			}

			else {
				goto makeInactive;
			}
		}

		// Cents
		if (source->oscType == OscType::SAMPLE && guides[s].audioFileHolder) { // guides[s].sampleHolder
			phaseIncrement = ((SampleHolderForVoice*)guides[s].audioFileHolder)->fineTuner.detune(phaseIncrement);
		}
		else {
			phaseIncrement = source->fineTuner.detune(phaseIncrement);
		}
		phaseIncrement = sound.fineTuner.detune(phaseIncrement); // master transpose

		// If only one unison
		if (sound.numUnison == 1) {
			unisonParts[0].sources[s].phaseIncrementStoredValue = phaseIncrement;
		}

		// Or if multiple unison
		else {
			for (int32_t u = 0; u < sound.numUnison; u++) {
				unisonParts[u].sources[s].phaseIncrementStoredValue = sound.unisonDetuners[u].detune(phaseIncrement);
			}
		}
	}

	// FM modulators
	if (synth_mode::hasModulators(sound.synthMode)) {
		for (int32_t m = 0; m < kNumModulators; m++) {

			if (!noteLocks.modulatorActive(sound, m, paramManager)) {
				continue; // Only if modulator active
			}

			int32_t transposedNoteCode = noteCodeWithMasterTranspose + sound.modulatorTranspose[m];
			// Unsigned, like the carrier branches above: with large negative transposes the sum is negative, and a
			// signed % would give a negative table index. Same result as before for everything else.
			int32_t noteWithinOctave = (uint16_t)(transposedNoteCode + 240 - 4) % 12;
			int32_t octave = (uint16_t)(transposedNoteCode + 240 - 4) / 12 - 10;
			int32_t shiftRightAmount = 20 - octave;

			int32_t phaseIncrement;

			if (shiftRightAmount >= 0) {
				phaseIncrement = noteFrequencyTable[noteWithinOctave] >> shiftRightAmount;
			}

			else {
				// Frequency too high to render! (Higher than 22.05kHz)
				for (int32_t u = 0; u < sound.numUnison; u++) {
					unisonParts[u].modulatorPhaseIncrement[m] = 0xFFFFFFFF; // Means "inactive"
				}
				continue;
			}

			// Cents
			phaseIncrement = sound.modulatorTransposers[m].detune(phaseIncrement);
			phaseIncrement = sound.fineTuner.detune(phaseIncrement); // master transpose

			// If only one unison
			if (sound.numUnison == 1) {
				unisonParts[0].modulatorPhaseIncrement[m] = phaseIncrement;
			}

			// Or if multiple unison
			else {
				for (int32_t u = 0; u < sound.numUnison; u++) {
					unisonParts[u].modulatorPhaseIncrement[m] = sound.unisonDetuners[u].detune(phaseIncrement);
				}
			}
		}
	}
}

void Voice::noteOff(ModelStackWithSoundFlags* modelStack, bool allowReleaseStage) {
	sustainDeferredNoteOff = false;

	for (int32_t s = 0; s < kNumSources; s++) {
		guides[s].noteOffReceived = true;
	}

	ParamManagerForTimeline* paramManager = (ParamManagerForTimeline*)modelStack->paramManager;
	Sound& sound = *static_cast<Sound*>(modelStack->modControllable);

	// Only do it if note-offs are meant to be processed for this sound (or this note's locks give envelope 1 a sustain
	// the sound's own values don't). Otherwise ignore it.
	if (sound.allowNoteTails(modelStack, true) || noteLocks.giveSustain(sound, paramManager)) {

		// If no release-stage, we'll stop as soon as we can
		if (!allowReleaseStage || !hasReleaseStage()) {
			envelopes[0].unconditionalRelease(EnvelopeStage::FAST_RELEASE);
		}

		// Or, do the release-stage
		else {
			for (int32_t e = 0; e < kNumEnvelopes; e++) {
				envelopes[e].noteOff(e, &sound, paramManager, this);
			}
		}
	}

	else {
		previouslyIgnoredNoteOff = true;
	}

	if (synth_mode::mayHaveResourceOscillators(sound.synthMode)) {
		for (int32_t s = 0; s < kNumSources; s++) {
			if (sound.sources[s].oscType == OscType::SAMPLE && guides[s].loopEndPlaybackAtByte) {
				for (int32_t u = 0; u < sound.numUnison; u++) {
					if (unisonParts[u].sources[s].active) {

						bool success =
						    unisonParts[u].sources[s].voiceSample->noteOffWhenLoopEndPointExists(this, &guides[s]);

						if (!success) {
							unisonParts[u].sources[s].unassign(false);
						}
					}
				}
			}
			else if (sound.sources[s].oscType == OscType::DX7) {
				for (int u = 0; u < sound.numUnison; u++) {
					if (unisonParts[u].sources[s].dxVoice) {
						unisonParts[u].sources[s].dxVoice->keyup();
					}
				}
			}
		}
	}

	for (int32_t s = 0; s < kNumSources; s++) {
		Source* source = &sound.sources[s];
		if (source->oscType == OscType::SAMPLE) {
			source->sampleControls.invertReversed = false; // Reset temporary flag back to normal
		}
	}
}

// Returns false if voice needs unassigning now
bool Voice::sampleZoneChanged(ModelStackWithSoundFlags* modelStack, int32_t s, MarkerType markerType) {

	AudioFileHolder* holder = guides[s].audioFileHolder;
	if (!holder) {
		return true; // If no holder, that means this Source/Sample is not currently playing, e.g. because its volume
		             // was set to 0.
	}

	ParamManagerForTimeline* paramManager = (ParamManagerForTimeline*)modelStack->paramManager;
	const Sound& sound = *static_cast<Sound*>(modelStack->modControllable);

	const Source& source = sound.sources[s];
	Sample* sample = (Sample*)holder->audioFile;

	// Keep a ping-pong that's on its way back going that way. It sees the markers mirrored
	bool pingpongReversed = guides[s].pingpongReversed;
	guides[s].setupPlaybackBounds(source.sampleControls.isCurrentlyReversed());
	guides[s].setPingpongReversed(pingpongReversed);
	if (pingpongReversed) {
		markerType = static_cast<MarkerType>(kNumMarkerTypes - 1 - util::to_underlying(markerType));
	}

	LoopType loopingType = guides[s].getLoopingType(sound.sources[s]);

	// Check we're still within bounds - for each unison part.
	// Well, that is, make sure we're not past the new end. Being before the start is ok, because we'll come back into
	// the still-remaining part soon enough.

	bool anyStillActive = false;

	for (int32_t u = 0; u < sound.numUnison; u++) {
		VoiceUnisonPartSource* voiceUnisonPartSource = &unisonParts[u].sources[s];

		if (voiceUnisonPartSource->active) {
			bool stillActive = voiceUnisonPartSource->voiceSample->sampleZoneChanged(
			    &guides[s], sample, source.sampleControls.isCurrentlyReversed(), markerType, loopingType,
			    getPriorityRating());
			if (!stillActive) {
				D_PRINTLN("returned false ---------");
				voiceUnisonPartSource->unassign(false);
			}
			else {
				anyStillActive = true;
			}
		}
	}

	// If none of this source still active, and no noise, see if the other source still has any...
	if (!anyStillActive && !noteLocks.noiseEverActive(sound, paramManager)) {

		s = 1 - s;

		if (!noteLocks.sourceEverActive(modelStack, s)) {
			return false;
		}
		else {
			for (int32_t u = 0; u < sound.numUnison; u++) {
				VoiceUnisonPartSource* voiceUnisonPartSource = &unisonParts[u].sources[s];
				if (voiceUnisonPartSource->active) {
					return true;
				}
			}
		}
	}

	return true;
}

uint32_t Voice::getLocalLFOPhaseIncrement(LFO_ID lfoId, deluge::modulation::params::Local param) {
	LFOConfig& config = sound.lfoConfig[lfoId];
	if (config.syncLevel == SYNC_LEVEL_NONE) {
		return paramFinalValues[param];
	}
	return sound.getSyncedLFOPhaseIncrement(config);
}

bool Voice::lpfIsOpen() const {
	constexpr int32_t kMaxResonance = 268435456; // Its knob at 25 of 50
	static int32_t openFrequency = 0;            // What the frequency knob's top comes to, worked out once
	if (openFrequency == 0) [[unlikely]] {
		openFrequency =
		    getFinalParameterValueExp(paramNeutralValues[params::LOCAL_LPF_FREQ],
		                              multiply_32x32_rshift32(0x7FFFFFD2, paramRanges[params::LOCAL_LPF_FREQ]));
	}
	return paramFinalValues[params::LOCAL_LPF_MORPH] <= 0
	       && paramFinalValues[params::LOCAL_LPF_RESONANCE] <= kMaxResonance
	       && paramFinalValues[params::LOCAL_LPF_FREQ] >= openFrequency;
}

bool Voice::hpfIsOpen() const {
	static int32_t openFrequency = -1; // What the frequency knob's bottom comes to, worked out once
	if (openFrequency < 0) [[unlikely]] {
		openFrequency = getFinalParameterValueExp(
		    paramNeutralValues[params::LOCAL_HPF_FREQ],
		    multiply_32x32_rshift32(std::numeric_limits<q31_t>::min(), paramRanges[params::LOCAL_HPF_FREQ]));
	}
	return paramFinalValues[params::LOCAL_HPF_MORPH] == 0 && paramFinalValues[params::LOCAL_HPF_FREQ] <= openFrequency;
}

// Before calling this, you must set the filterSetConfig's doLPF and doHPF to default values

// Returns false if became inactive and needs unassigning
[[gnu::hot]] bool Voice::render(ModelStackWithSoundFlags* modelStack, int32_t* soundBuffer, int32_t numSamples,
                                bool soundRenderingInStereo, bool applyingPanAtVoiceLevel, uint32_t sourcesChanged,
                                bool doLPF, bool doHPF, int32_t externalPitchAdjust, SharedPatching* shared) {
	// we spread out over a render cycle - allocating and starting the voice takes more time than rendering it so this
	// avoids the cpu spike at note on
	if (justCreated == false) {
		justCreated = true;
		sourcesMissed = sourcesChanged;
		return true;
	}
	sourcesChanged |= std::exchange(sourcesMissed, 0);
	GeneralMemoryAllocator::get().checkStack("Voice::render");

	ParamManagerForTimeline* paramManager = (ParamManagerForTimeline*)modelStack->paramManager;
	Sound& sound = *static_cast<Sound*>(modelStack->modControllable);

	bool didStereoTempBuffer = false;

	// If we've previously ignored a note-off, we need to check that the user hasn't changed the preset so that we're
	// now waiting for a note-off again
	if (previouslyIgnoredNoteOff && sound.allowNoteTails(modelStack, true)) {
		noteOff(modelStack);
	}

	// Do envelopes - if they're patched to something (always do the first one though)
	for (int32_t e = 0; e < kNumEnvelopes; e++) {
		if (e == 0
		    || (paramManager->getPatchCableSet()->sourcesPatchedToAnything[GLOBALITY_LOCAL]
		        & (1 << (util::to_underlying(PatchSource::ENVELOPE_0) + e)))) {
			int32_t old = sourceValues[util::to_underlying(PatchSource::ENVELOPE_0) + e];
			int32_t release = paramFinalValues[params::LOCAL_ENV_0_RELEASE + e];
			if (e == 0 && overrideAmplitudeEnvelopeReleaseRate) {
				release = overrideAmplitudeEnvelopeReleaseRate;
			}
			sourceValues[util::to_underlying(PatchSource::ENVELOPE_0) + e] = envelopes[e].render(
			    numSamples, paramFinalValues[params::LOCAL_ENV_0_ATTACK + e],
			    paramFinalValues[params::LOCAL_ENV_0_DECAY + e], paramFinalValues[params::LOCAL_ENV_0_SUSTAIN + e],
			    release, sound.envelopeConfig[e],
			    sourceValues[util::to_underlying(sound.envelopeConfig[e].follow == deluge::modulation::EnvelopeFollow::Y
			                                         ? PatchSource::Y
			                                         : PatchSource::AFTERTOUCH)]);
			uint32_t anyChange = (old != sourceValues[util::to_underlying(PatchSource::ENVELOPE_0) + e]);
			anyChange |= envelopesNeedPatching;
			sourcesChanged |= anyChange << (util::to_underlying(PatchSource::ENVELOPE_0) + e);
		}
	}
	envelopesNeedPatching = false;

	bool unassignVoiceAfter =
	    (envelopes[0].state == EnvelopeStage::OFF)
	    || (envelopes[0].state > EnvelopeStage::DECAY
	        && sourceValues[util::to_underlying(PatchSource::ENVELOPE_0)] == std::numeric_limits<int32_t>::min());
	// Local LFO
	if (paramManager->getPatchCableSet()->sourcesPatchedToAnything[GLOBALITY_LOCAL]
	    & (1 << util::to_underlying(PatchSource::LFO_LOCAL_1))) {
		int32_t old = sourceValues[util::to_underlying(PatchSource::LFO_LOCAL_1)];
		// TODO: Same as with LFO1, there should be no reason to recompute the phase increment
		// for every sample.
		sourceValues[util::to_underlying(PatchSource::LFO_LOCAL_1)] = lfo2.render(
		    numSamples, sound.lfoConfig[LFO2_ID], getLocalLFOPhaseIncrement(LFO2_ID, params::LOCAL_LFO_LOCAL_FREQ_1));
		uint32_t anyChange = (old != sourceValues[util::to_underlying(PatchSource::LFO_LOCAL_1)]);
		sourcesChanged |= anyChange << util::to_underlying(PatchSource::LFO_LOCAL_1);
	}
	if (paramManager->getPatchCableSet()->sourcesPatchedToAnything[GLOBALITY_LOCAL]
	    & (1 << util::to_underlying(PatchSource::LFO_LOCAL_2))) {
		int32_t old = sourceValues[util::to_underlying(PatchSource::LFO_LOCAL_2)];
		// TODO: Same as with LFO1, there should be no reason to recompute the phase increment
		// for every sample.
		sourceValues[util::to_underlying(PatchSource::LFO_LOCAL_2)] = lfo4.render(
		    numSamples, sound.lfoConfig[LFO4_ID], getLocalLFOPhaseIncrement(LFO4_ID, params::LOCAL_LFO_LOCAL_FREQ_2));
		uint32_t anyChange = (old != sourceValues[util::to_underlying(PatchSource::LFO_LOCAL_2)]);
		sourcesChanged |= anyChange << util::to_underlying(PatchSource::LFO_LOCAL_2);
	}

	// MPE params

	expressionSourcesCurrentlySmoothing |= sound.expressionSourcesChangedAtSynthLevel;

	if (expressionSourcesCurrentlySmoothing.any()) {
		expressionSourcesFinalValueChanged |= expressionSourcesCurrentlySmoothing;

		for (int32_t i = 0; i < kNumExpressionDimensions; i++) {
			if (expressionSourcesCurrentlySmoothing[i]) {

				int32_t targetValue = combineExpressionValues(sound, i);

				int32_t diff = (targetValue >> 8) - (sourceValues[i + util::to_underlying(PatchSource::X)] >> 8);

				if (diff == 0) {
					expressionSourcesCurrentlySmoothing[i] = false;
				}
				else {
					int32_t amountToAdd = diff * numSamples / 4;
					sourceValues[i + util::to_underlying(PatchSource::X)] += amountToAdd;
				}
			}
		}
	}

	sourcesChanged |= expressionSourcesFinalValueChanged.to_ulong() << util::to_underlying(PatchSource::X);

	expressionSourcesFinalValueChanged.reset();

	// Patch all the sources to their parameters
	if (sourcesChanged) {
		for (int32_t s = 0; s < util::to_underlying(kFirstLocalSource); s++) {
			sourceValues[s] = sound.globalSourceValues[s];
		}
		patcher.performPatching(sourcesChanged, sound, *paramManager, shared);
	}

	// Sort out pitch
	int32_t overallPitchAdjust = paramFinalValues[params::LOCAL_PITCH_ADJUST];

	// Pitch adjust from "external" - e.g. the Kit
	if (externalPitchAdjust != kMaxSampleValue) {
		int32_t output = multiply_32x32_rshift32_rounded(overallPitchAdjust, externalPitchAdjust);
		if (output > 8388607) {
			output = 8388607; // Limit it a bit. Not really quite sure if necessary?
		}
		overallPitchAdjust = output << 8;
	}

	// Pitch adjust via MIDI pitch bend and MPE
	uint8_t const* bendRanges = FlashStorage::defaultBendRange;
	ExpressionParamSet* expressionParams = paramManager->getExpressionParamSet();
	if (expressionParams) {
		bendRanges = expressionParams->bendRanges;
	}

	int32_t totalBendAmount = // Comes out as a 32-bit number representing a range of +-192 semitones
	    (sound.monophonicExpressionValues[0] / 192) * bendRanges[BEND_RANGE_MAIN]
	    + (localExpressionSourceValuesBeforeSmoothing[0] / 192) * bendRanges[BEND_RANGE_FINGER_LEVEL];

	overallPitchAdjust = getExp(overallPitchAdjust, totalBendAmount >> 1);

	// Porta
	if (portaEnvelopePos < 8388608) {
		int32_t envValue = getDecay4(portaEnvelopePos, 23);
		int32_t pitchAdjustmentHere =
		    kMaxSampleValue + (multiply_32x32_rshift32_rounded(envValue, portaEnvelopeMaxAmplitude) << 1);

		int32_t a = multiply_32x32_rshift32_rounded(overallPitchAdjust, pitchAdjustmentHere);
		if (a > 8388607) {
			a = 8388607; // Prevent overflow! Happened to Matt Bates
		}
		overallPitchAdjust = a << 8;

		// Move envelope on. Using the "release rate" lookup table gives by far the best range of speed values
		int32_t envelopeSpeed = lookupReleaseRate(cableToExpParamShortcut(
		                            paramManager->getUnpatchedValueForRender(params::UNPATCHED_PORTAMENTO)))
		                        >> 13;
		portaEnvelopePos += envelopeSpeed * numSamples;
	}

	// Decide whether to do an auto-release for sample. Despite this being envelope-related, meaning we'd ideally prefer
	// to do it before patching, we can only do it after because we need to know pitch

	// If not already releasing and some release is set, and no noise-source...
	//@todo - cache this, it never changes
	if (synth_mode::mayHaveResourceOscillators(sound.synthMode) && envelopes[0].state < EnvelopeStage::RELEASE
	    && hasReleaseStage() && !noteLocks.noiseEverActive(sound, paramManager)) {

		uint32_t whichSourcesNeedAttention = 0;

		// We only want to do this if all active sources are play-once samples
		// For each source...
		for (int32_t s = 0; s < kNumSources; s++) {
			Source* source = &sound.sources[s];

			// If this source isn't enabled, skip it
			if (!noteLocks.sourceEverActive(modelStack, s)) {
				continue;
			}

			// If it's not a sample, or it's not a play-once, or it has a loop-end point but we haven't received the
			// note-off, then we don't want the auto-release feature for it
			if (source->oscType != OscType::SAMPLE
			    || source->repeatMode
			           != SampleRepeatMode::ONCE // Don't do it for anything else. STRETCH is too hard to calculate
			    || !guides[s].audioFileHolder
			    || (((SampleHolderForVoice*)guides[s].audioFileHolder)->loopEndPos && !guides[s].noteOffReceived)) {
				goto skipAutoRelease;
			}

			whichSourcesNeedAttention |= (1 << s);
		}

		// If either / both sources need attention...
		// only happens for auto release of play once samples - we probably don't get here
		if (whichSourcesNeedAttention) [[unlikely]] {

			int32_t releaseStageLengthSamples =
			    (uint32_t)8388608 / (uint32_t)paramFinalValues[params::LOCAL_ENV_0_RELEASE];

			int32_t highestNumSamplesLeft = 0;

			// For each source...
			for (int32_t s = 0; s < kNumSources; s++) {

				// If it needed attention...
				if (whichSourcesNeedAttention & (1 << s)) {

					// This Source needs an auto release applied. Calculate for the last unison, because that'll have
					// the higher pitch, so will be ending soonest
					VoiceUnisonPartSource* voiceUnisonPartSource = &unisonParts[sound.numUnison - 1].sources[s];
					if (!voiceUnisonPartSource->active) {
						continue;
					}

					VoiceSample* voiceSample = voiceUnisonPartSource->voiceSample;

					Sample* sample = (Sample*)guides[s].audioFileHolder->audioFile;
					Cluster* cluster = voiceSample->clusters[0];
					int32_t bytePos = voiceSample->getPlayByteLowLevel(sample, &guides[s]);

					int32_t bytesLeft =
					    (int32_t)((uint32_t)guides[s].endPlaybackAtByte - (uint32_t)bytePos) * guides[s].playDirection;

					Source* source = &sound.sources[s];
					int32_t bytesPerSample = sample->byteDepth * sample->numChannels;

					int32_t releaseStageLengthBytes = releaseStageLengthSamples * bytesPerSample;

					// Work out the actual sample read rate, from the "native" read rate for the last unison, combined
					// with the "pitch adjust" amount, and the pitch adjust for this source alone. If the pitch goes
					// crazy-high, this will fall through and prevent auto-release from happening
					uint32_t actualSampleReadRate = voiceUnisonPartSource->phaseIncrementStoredValue;
					if (!adjustPitch(actualSampleReadRate, overallPitchAdjust)) {
						continue;
					}
					if (!adjustPitch(actualSampleReadRate, paramFinalValues[params::LOCAL_OSC_A_PITCH_ADJUST + s])) {
						continue;
					}
					// TODO: actualSampleReadRate should probably be affected by time stretching, too. BUT that'd stuff
					// up some existing users' songs - e.g. Michael B's one I tried during V3.0 beta phase, July 2019

					// Scale that according to our resampling rate
					if (actualSampleReadRate != kMaxSampleValue) {
						releaseStageLengthBytes = ((int64_t)releaseStageLengthBytes * actualSampleReadRate) >> 24;
					}

					// If this sample says it's not time to do auto-release yet, then we don't want to do it yet, so get
					// out
					if (bytesLeft >= releaseStageLengthBytes) {
						goto skipAutoRelease;
					}

					// And also see how many audio samples were left for this source. Only do this in here because it
					// involves time-consuming division
					int32_t samplesLeft = bytesLeft / (bytesPerSample);

					// Scale that according to our resampling rate
					if (actualSampleReadRate != kMaxSampleValue) {
						samplesLeft = (((int64_t)samplesLeft << 24) / actualSampleReadRate);
					}

					highestNumSamplesLeft = std::max(highestNumSamplesLeft, samplesLeft);
				}
			}

			// If we're still here, then *all* sources which needed attention say yes do it now, so do it
			// Just do this for the amplitude envelope
			overrideAmplitudeEnvelopeReleaseRate = 8388608 / highestNumSamplesLeft;
			if (envelopes[0].state == EnvelopeStage::ATTACK && envelopes[0].pos == 0) {
				envelopes[0].lastValue = 1.f;
			}
			envelopes[0].unconditionalRelease();
		}
	}
skipAutoRelease: {}

	if (!doneFirstRender && paramFinalValues[params::LOCAL_ENV_0_ATTACK] > 245632) {
		for (int32_t m = 0; m < kNumModulators; m++) {
			modulatorAmplitudeLastTime[m] = paramFinalValues[params::LOCAL_MODULATOR_0_VOLUME + m];
		}
	}

	// Apply envelope 0 to volume. This takes effect as a cut only; when the envelope is at max height, volume is
	// unaffected. Important that we use lshiftAndSaturate here - otherwise, number can overflow if combining high
	// velocity patching with big LFO
	int32_t overallOscAmplitude = lshiftAndSaturate<2>(
	    multiply_32x32_rshift32(paramFinalValues[params::LOCAL_VOLUME],
	                            (sourceValues[util::to_underlying(PatchSource::ENVELOPE_0)] >> 1) + 1073741824));

	// This is the gain which gets applied to compensate for any change in gain that the filter is going to cause
	int32_t filterGain;

	// Prepare the filters
	// Checking if filters should run now happens within the filterset
	FilterMode lpfMode = doLPF ? sound.lpfMode : FilterMode::OFF;
	FilterMode hpfMode = doHPF ? sound.hpfMode : FilterMode::OFF;
	const SynthMode synthMode = sound.getSynthMode();
	// Switched on during a note, a low-pass has to fade in where nothing makes up for its gain, so it has to run
	const bool lpfFadesIn =
	    doneFirstRender && !filterSet.isLPFOn() && !synth_mode::appliesOverallAmplitudeAfterFilter(synthMode);
	const bool lpfIsColdLadder = lpfMode == FilterMode::TRANSISTOR_12DB || lpfMode == FilterMode::TRANSISTOR_24DB;
	filterGain = filterSet.setConfig(
	    paramFinalValues[params::LOCAL_LPF_FREQ], paramFinalValues[params::LOCAL_LPF_RESONANCE], lpfMode,
	    paramFinalValues[params::LOCAL_LPF_MORPH], paramFinalValues[params::LOCAL_HPF_FREQ],
	    (paramFinalValues[params::LOCAL_HPF_RESONANCE]), // >> StorageManager::devVarA) << StorageManager::devVarA,
	    hpfMode, paramFinalValues[params::LOCAL_HPF_MORPH], sound.volumeNeutralValueForUnison << 1, sound.filterRoute,
	    false, nullptr, lpfIsColdLadder && filterSet.mayPassLPFOpen() && !lpfFadesIn && lpfIsOpen(),
	    hpfMode != FilterMode::OFF && filterSet.mayPassHPFOpen()
	        && hpfIsOpen()); // Level adjustment for unison now happens *before* the filter!

	// A lowpass gate in the LPF slot (dsp/filter/lpg.h) is lit by the level above, the one the voice would play at, and
	// is the VCA: from here on overallOscAmplitude is the gate's level for the end of this block (the light's, the
	// cell's or a blend, as its mode says), which the output loop ramps to as it would the plain VCA's. Not in FM,
	// whose level goes into its carriers, before the filter: there the gate is a filter alone.
	const bool lpgOn = filterSet.isLPGOn();
	bool levelFromLPG = false;
	if (lpgOn) [[unlikely]] {
		levelFromLPG = synth_mode::appliesOverallAmplitudeAfterFilter(synthMode);
		overallOscAmplitude = filterSet.lpg().control(overallOscAmplitude, numSamples, levelFromLPG);
		// Once envelope 1 has ended (its light is 0) a gate that sets the level rings out, the cell going dark at its
		// own speed, until it's below the floor or the voice is cut short; then its last block takes the level to 0
		if (unassignVoiceAfter && levelFromLPG) {
			if (filterSet.lpg().keepRinging(overallOscAmplitude)) {
				unassignVoiceAfter = false;
			}
			else {
				overallOscAmplitude = 0;
			}
		}
	}

	int32_t sourceAmplitudes[kNumSources];
	int32_t sourceAmplitudeIncrements[kNumSources];

	bool modulatorsActive[kNumModulators];
	int32_t modulatorAmplitudeIncrements[kNumModulators];

	int32_t overallOscillatorAmplitudeIncrement;

	// If not ringmod, then sources need their volume calculated
	if (synth_mode::sourceVolumeApplies(synthMode)) [[likely]] {

		// params::LOCAL_OSC_x_VOLUME can normally only be up to a quarter of full range, but patching can make it up to
		// full-range overallOscAmplitude (same range as) params::LOCAL_VOLUME, is the same.

		// Let's impose a new limit, that only a total of 4x amplification via patching is possible (not 16x).
		// Chances are, the user won't even need that much, let alone would have the osc volume *and* the synth master
		// volume on full We then have space to make each osc's amplitude 4x what it could have been otherwise

		// If FM, we work the overall amplitude into each oscillator's, to avoid having to do an extra multiplication
		// for every audio sample at the end
		if (!synth_mode::appliesOverallAmplitudeAfterFilter(synthMode)) {

			// Apply compensation for unison
			overallOscAmplitude =
			    multiply_32x32_rshift32_rounded(overallOscAmplitude, sound.volumeNeutralValueForUnison) << 3;

			int32_t a = multiply_32x32_rshift32(paramFinalValues[params::LOCAL_OSC_A_VOLUME], overallOscAmplitude);
			int32_t b = multiply_32x32_rshift32(paramFinalValues[params::LOCAL_OSC_B_VOLUME], overallOscAmplitude);

			// Clip off those amplitudes before they get too high. I think these were originally intended to stop the
			// amplitude rising to more than "4", whatever that meant?
			sourceAmplitudes[0] = std::min(a, (int32_t)134217727);
			sourceAmplitudes[1] = std::min(b, (int32_t)134217727);
		}

		// Or if subtractive, we don't do that, because we do want to apply the overall amplitude *after* the filter
		else {
			if (sound.hasFilters()) {
				sourceAmplitudes[0] =
				    multiply_32x32_rshift32_rounded(paramFinalValues[params::LOCAL_OSC_A_VOLUME], filterGain);
				sourceAmplitudes[1] =
				    multiply_32x32_rshift32_rounded(paramFinalValues[params::LOCAL_OSC_B_VOLUME], filterGain);
			}
			else {
				sourceAmplitudes[0] = paramFinalValues[params::LOCAL_OSC_A_VOLUME] >> 4;
				sourceAmplitudes[1] = paramFinalValues[params::LOCAL_OSC_B_VOLUME] >> 4;
			}
		}

		// Apply each sample's own level trim, so round-robin takes recorded at different levels can be
		// balanced against each other. The variant is resolved once at note-on and fixed for the note,
		// so this is a constant scale folded in here - once per source per render block - rather than
		// anything per-sample. Attenuation only, so it can't push the amplitude past the headroom the
		// limits above are protecting.
		for (int32_t s = 0; s < kNumSources; s++) {
			// hasMultisampleRanges() as well as the type, as at note-on: it's what says the holder really is
			// a sample's.
			if (sound.sources[s].oscType != OscType::SAMPLE || !sound.sources[s].hasMultisampleRanges()
			    || guides[s].audioFileHolder == nullptr) {
				continue;
			}
			uint8_t trim = static_cast<SampleHolderForVoice*>(guides[s].audioFileHolder)->volume;
			if (trim < kVariantVolumeUnity) {
				sourceAmplitudes[s] = (int32_t)(((int64_t)sourceAmplitudes[s] * trim) / kVariantVolumeUnity);
			}
		}

		bool shouldAvoidIncrementing = doneFirstRender ? (filterGainLastTime != filterGain)
		                                               : (paramFinalValues[params::LOCAL_ENV_0_ATTACK] > 245632);

		if (shouldAvoidIncrementing) {
			for (int32_t s = 0; s < kNumSources; s++) {
				sourceAmplitudesLastTime[s] = sourceAmplitudes[s];
			}
		}

		for (int32_t s = 0; s < kNumSources; s++) {
			sourceAmplitudeIncrements[s] =
			    deluge::divideBySmall((int32_t)(sourceAmplitudes[s] - sourceAmplitudesLastTime[s]), numSamples);
		}

		filterGainLastTime = filterGain;

		// If FM, cache whether modulators are active
		if (synth_mode::hasModulators(synthMode)) {
			for (int32_t m = 0; m < kNumModulators; m++) {
				modulatorsActive[m] =
				    (paramFinalValues[params::LOCAL_MODULATOR_0_VOLUME + m] != 0 || modulatorAmplitudeLastTime[m] != 0);

				// The virtual analog and physical engines read a warper's level themselves (as its colour, and as a
				// resonator's output level), so they skip this ramp. Each ramps it across the block itself.
				if (modulatorsActive[m] && !synth_mode::hasPairedSources(synthMode)) {
					modulatorAmplitudeIncrements[m] =
					    deluge::divideBySmall((int32_t)(paramFinalValues[params::LOCAL_MODULATOR_0_VOLUME + m]
					                                    - modulatorAmplitudeLastTime[m]),
					                          numSamples);
				}
			}
		}
	}

	int32_t sourceWaveIndexIncrements[kNumSources];

	if (synth_mode::appliesOverallAmplitudeAfterFilter(synthMode)) {
		// No attack: the first block starts at full level. Not a lowpass gate's level, whose cell takes its own (few
		// ms) to light, from dark
		if (!doneFirstRender && paramFinalValues[params::LOCAL_ENV_0_ATTACK] > 245632
		    && !(levelFromLPG && filterSet.lpg().drivesLevel())) {
			overallOscAmplitudeLastTime = overallOscAmplitude;
		}
		overallOscillatorAmplitudeIncrement =
		    deluge::divideBySmall((int32_t)(overallOscAmplitude - overallOscAmplitudeLastTime), numSamples);
	}

	// The virtual analog and physical engines read the wave index themselves (as the oscillator's colour), so they skip
	// this ramp. Virtual analog ramps the wave index across the block itself; physical takes the block's current value.
	if (synth_mode::oscTypeApplies(synthMode) && !synth_mode::hasPairedSources(synthMode)) {
		for (int32_t s = 0; s < kNumSources; s++) {
			sourceWaveIndexIncrements[s] = deluge::divideBySmall(
			    (int32_t)(paramFinalValues[params::LOCAL_OSC_A_WAVE_INDEX + s] - sourceWaveIndexesLastTime[s]),
			    numSamples);
		}
	}

	const bool firstRender = !doneFirstRender;
	doneFirstRender = true;

	uint32_t oscSyncPos[kMaxNumVoicesUnison];
	bool doingOscSync = noteLocks.oscSyncCurrently(sound, paramManager);

	// Oscillator sync
	if (doingOscSync) {
		for (int32_t u = 0; u < sound.numUnison; u++) {
			oscSyncPos[u] = unisonParts[u].sources[0].oscPos;
		}
	}

	// whether stereo unison actually is active. if stereo is being vetoed from higher up, don't do it.
	bool stereoUnison = sound.unisonStereoSpread && sound.numUnison > 1 && soundRenderingInStereo;

	int32_t* oscBuffer;
	bool anythingInOscBuffer = false;
	int32_t sourceAmplitudesNow[kNumSources];
	for (int32_t s = 0; s < kNumSources; s++) {
		sourceAmplitudesNow[s] = sourceAmplitudesLastTime[s];
	}

	int32_t amplitudeL, amplitudeR;
	bool doPanning;

	bool overwriteOscBuffer = false;

	// two first indicies are reserved in case we need stereo for unison spread
	oscBuffer = spareRenderingBuffer[0];
	// KEOS's stereo width: the engine renders its side pair per channel while the Width knob is up, so the
	// oscBuffer becomes an interleaved stereo temp buffer, consumed like stereo unison's. Gated on
	// soundRenderingInStereo — a mono output (speaker-only) would be written as stereo and corrupted. Per
	// block: a knob turned mid-note simply switches the path from the next block on.
	const bool keosWide =
	    soundRenderingInStereo && synthMode == SynthMode::KEOS && paramFinalValues[params::LOCAL_KEOS_WIDTH] > 0;
	int32_t channels = (stereoUnison || keosWide) ? 2 : 1;

	int32_t const* const oscBufferEnd = oscBuffer + numSamples * channels;

	// If any noise, do that. By cutting a corner here, we do it just once for all "unison", rather than for each
	// unison. Increasing number of unison cuts the volume of the oscillators
	if (paramFinalValues[params::LOCAL_NOISE_VOLUME] != 0 && synth_mode::hasNoise(synthMode)) [[unlikely]] {

		// This was >>2, but because I had a bug in V2.0.x which made noise too loud if filter on,
		// I'm now making this louder to compensate and remain consistent by going just >>1.
		// So now I really need to make it so that sounds made before V2.0 halve their noise volume... (Hey, did I
		// ever do this? Who knows...)
		int32_t n = paramFinalValues[params::LOCAL_NOISE_VOLUME] >> 1;
		if (sound.hasFilters()) {
			n = multiply_32x32_rshift32(n, filterGain) << 4;
		}

		// Perform the same limiting that we do above for the oscillators
		int32_t noiseAmplitude = std::min(n, (int32_t)268435455) >> 2;

		int32_t* __restrict__ thisSample = oscBuffer;
		do {
			*thisSample = multiply_32x32_rshift32(getNoise(), noiseAmplitude);
			thisSample++;
		} while (thisSample != oscBufferEnd);

		anythingInOscBuffer = true;
	}

	// Otherwise, clear the buffer. Not for the virtual analog and physical engines, whose first part writes over it
	// instead (but with stereo unison, when its parts are panned into it): a clear of a short block is mostly memset's
	// own overhead
	else if (!synth_mode::hasPairedSources(synthMode) || stereoUnison) {
		memset(oscBuffer, 0, channels * numSamples * sizeof(int32_t));
	}
	else {
		overwriteOscBuffer = true;
	}

	// Even if first rendering into a local Voice buffer, we'll very often still just do panning at the Sound level
	if (!applyingPanAtVoiceLevel) {
		doPanning = false;
	}
	else {
		// Set up panning
		doPanning = (AudioEngine::renderInStereo
		             && shouldDoPanning(paramFinalValues[params::LOCAL_PAN], &amplitudeL, &amplitudeR));
	}

	uint32_t sourcesToRenderInStereo = 0;

	switch (synthMode) {
	// Normal mode: subtractive / samples. We do each source first, for all unison
	case SynthMode::SUBTRACTIVE: {
		bool unisonPartBecameInactive = false;

		uint32_t oscSyncPhaseIncrement[kMaxNumVoicesUnison];

		// First, render any mono sources, and note whether there are any stereo ones
		for (int32_t s = 0; s < kNumSources; s++) {

			uint32_t* getPhaseIncrements = nullptr;
			bool getOutAfterGettingPhaseIncrements = false;

			// If we're doing osc sync and this is osc A...
			if ((s == 0) && doingOscSync) {
				getPhaseIncrements = oscSyncPhaseIncrement;
			}

			// This this source isn't active...
			if (!noteLocks.sourceActiveCurrently(sound, s, paramManager)) {

				// If we're doing osc sync...
				if (getPhaseIncrements) {
					getOutAfterGettingPhaseIncrements = true;

					// Otherwise, skip it
				}
				else {
					continue;
				}
			}

			if (!sound.sources[s].renderInStereo(&sound, (SampleHolder*)guides[s].audioFileHolder)) {
				renderBasicSource(sound, paramManager, s, oscBuffer, numSamples, false, sourceAmplitudesNow[s],
				                  &unisonPartBecameInactive, overallPitchAdjust, (s == 1) && doingOscSync, oscSyncPos,
				                  oscSyncPhaseIncrement, sourceAmplitudeIncrements[s], getPhaseIncrements,
				                  getOutAfterGettingPhaseIncrements, sourceWaveIndexIncrements[s]);
				anythingInOscBuffer = true;
			}
			else {
				sourcesToRenderInStereo |= (1 << s);
			}
		}

		// If any sources need rendering in stereo
		if (sourcesToRenderInStereo) {

			// If we've already got something mono in the buffer, copy that to the right-channel buffer
			if (anythingInOscBuffer) {
				for (int32_t i = numSamples - 1; i >= 0; i--) {
					oscBuffer[(i << 1) + 1] = oscBuffer[i];
					oscBuffer[(i << 1)] = oscBuffer[i];
				}
			}

			// Otherwise, make it blank
			else {
				memset(&oscBuffer[numSamples], 0, numSamples * sizeof(int32_t));
			}

			// Render each source that's stereo. Osc sync must still be applied here: with stereo unison spread, both
			// sources get deferred into this path (see Source::renderInStereo()), so we have to capture osc A's phase
			// increments and sync osc B to them just like the mono path above does.
			for (int32_t s = 0; s < kNumSources; s++) {
				if (sourcesToRenderInStereo & (1 << s)) {

					uint32_t* getPhaseIncrements = ((s == 0) && doingOscSync) ? oscSyncPhaseIncrement : nullptr;
					bool getOutAfterGettingPhaseIncrements =
					    getPhaseIncrements && !noteLocks.sourceActiveCurrently(sound, s, paramManager);

					renderBasicSource(sound, paramManager, s, oscBuffer, numSamples, true, sourceAmplitudesNow[s],
					                  &unisonPartBecameInactive, overallPitchAdjust, (s == 1) && doingOscSync,
					                  oscSyncPos, oscSyncPhaseIncrement, sourceAmplitudeIncrements[s],
					                  getPhaseIncrements, getOutAfterGettingPhaseIncrements,
					                  sourceWaveIndexIncrements[s]);
				}
			}

			didStereoTempBuffer = true;
		}

		// If any unison part became inactive (for either source), and no noise-source, then it might be time to
		// unassign the voice...
		if (unisonPartBecameInactive && areAllUnisonPartsInactive(*modelStack)) {

			// If no filters, we can just unassign
			if (!filterSet.isOn()) {
				unassignVoiceAfter = true;
			}

			// Otherwise, must do a fast-release to avoid a click (and with nothing left to play, a gate has nothing to
			// ring out)
			else {
				filterSet.lpg().cutTail();
				if (envelopes[0].state < EnvelopeStage::FAST_RELEASE) {
					envelopes[0].unconditionalRelease(EnvelopeStage::FAST_RELEASE);
				}
			}
		}
		break;
	}

	// Otherwise (FM and ringmod) we go through each unison first, and for each one we render both sources together
	case SynthMode::FM:
	case SynthMode::RINGMOD: {
		if (stereoUnison) {
			// oscBuffer is always a stereo temp buffer
			didStereoTempBuffer = true;
		}

		// For each unison part
		for (int32_t u = 0; u < sound.numUnison; u++) {

			int32_t unisonAmplitudeL = stereoUnison ? sound.unisonAmplitudeL[u] : 1073741823;
			int32_t unisonAmplitudeR = stereoUnison ? sound.unisonAmplitudeR[u] : 1073741823;

			// Work out the phase increments of the two sources. If these are too high, sourceAmplitudes[s] is set to 0.
			// Yes this will affect all unison parts, which seems like it's not what we want, but since we're traversing
			// the unison parts in ascending frequency, it's fine!

			uint32_t phaseIncrements[kNumSources];
			for (int32_t s = 0; s < kNumSources; s++) {
				phaseIncrements[s] = unisonParts[u].sources[s].phaseIncrementStoredValue;
			}

			// If overall pitch adjusted...
			if (overallPitchAdjust != kMaxSampleValue) {
				for (int32_t s = 0; s < kNumSources; s++) {
					if (!adjustPitch(phaseIncrements[s], overallPitchAdjust)) {
						if (synthMode == SynthMode::RINGMOD) {
							goto skipUnisonPart;
						}
						else {
							sourceAmplitudes[s] = 0; // For FM
						}
					}
				}
			}

			// If individual source pitch adjusted...
			for (int32_t s = 0; s < kNumSources; s++) {
				if (!adjustPitch(phaseIncrements[s], paramFinalValues[params::LOCAL_OSC_A_PITCH_ADJUST + s])) {
					if (synthMode == SynthMode::RINGMOD) {
						goto skipUnisonPart;
					}
					else {
						sourceAmplitudes[s] = 0; // For FM
					}
				}
			}

			// If ringmod
			if (synthMode == SynthMode::RINGMOD) [[unlikely]] {

				int32_t amplitudeForRingMod = 1 << 27;

				if (sound.hasFilters()) {
					amplitudeForRingMod = multiply_32x32_rshift32_rounded(amplitudeForRingMod, filterGain) << 4;
				}

				// Each source is rendered into its own spare buffer row: source 0 into row 3, source 1 into row 2. Only
				// source 1 can be synced, and the osc sync renderer writes 4 samples at a time, so it can write up to 3
				// samples past numSamples - with a full-size render, into the start of the next row. So source 1 goes
				// first, into row 2, and source 0 then overwrites that spill when it renders row 3. (A synced source in
				// row 3 would write past the end of spareRenderingBuffer.)
				for (int32_t s = 1; s >= 0; s--) {
					bool doingOscSyncThisOscillator = (s == 1) && doingOscSync;
					int32_t* sourceBuffer = spareRenderingBuffer[3 - s];

					// Work out pulse width, from parameter. This has no effect if we're not actually using square
					// waves, but just do it anyway, it's a simple calculation
					int32_t pulseWidth =
					    (uint32_t)lshiftAndSaturate<1>(paramFinalValues[params::LOCAL_OSC_A_PHASE_WIDTH + s]);

					OscType oscType = sound.sources[s].oscType;

					// Non-wavetable sources have no audioFileHolder; renderOsc only reads the
					// WaveTable for OscType::WAVETABLE, but the unconditional dereference here
					// was a null-pointer read (benign on target where address 0 is mapped).
					WaveTable* waveTable = (oscType == OscType::WAVETABLE)
					                           ? static_cast<WaveTable*>(guides[s].audioFileHolder->audioFile)
					                           : nullptr;

					dsp::Oscillator::renderOsc(
					    oscType, 0, sourceBuffer, sourceBuffer + numSamples, numSamples, phaseIncrements[s], pulseWidth,
					    &unisonParts[u].sources[s].oscPos, false, 0, doingOscSyncThisOscillator, oscSyncPos[u],
					    phaseIncrements[0], sound.oscRetriggerPhase[s], sourceWaveIndexIncrements[s],
					    sourceWaveIndexesLastTime[s], waveTable, &unisonParts[u].sources[s].oscAux);

					// Sine and triangle waves come out bigger in fixed-amplitude rendering (for arbitrary reasons), so
					// we need to compensate
					if (oscType == OscType::SAW || oscType == OscType::ANALOG_SAW_2) {
						amplitudeForRingMod <<= 1;
					}
					else if (oscType == OscType::WAVETABLE || oscType == OscType::SUPERSAW) {
						amplitudeForRingMod <<= 2;
					}
				}

				int32_t* __restrict__ output = oscBuffer;
				int32_t* __restrict__ input0 = spareRenderingBuffer[3]; // Source 0
				int32_t* __restrict__ input1 = spareRenderingBuffer[2]; // Source 1

				if (stereoUnison) {
					int32_t const* const oscBufferEnd = oscBuffer + 2 * numSamples;
					do {
						int32_t out = multiply_32x32_rshift32_rounded(multiply_32x32_rshift32(*input0, *input1),
						                                              amplitudeForRingMod);
						*output++ += multiply_32x32_rshift32(out, unisonAmplitudeL) << 2;
						*output++ += multiply_32x32_rshift32(out, unisonAmplitudeR) << 2;
						input0++;
						input1++;
					} while (output != oscBufferEnd);
				}
				else {
					int32_t const* const oscBufferEnd = oscBuffer + numSamples;
					do {
						*output += multiply_32x32_rshift32_rounded(multiply_32x32_rshift32(*input0, *input1),
						                                           amplitudeForRingMod);
						input0++;
						input1++;
					} while (++output != oscBufferEnd);
				}
			}

			// Or if FM
			else {

				// If overall pitch adjusted, adjust modulator pitches
				uint32_t phaseIncrementModulator[kNumModulators];
				for (int32_t m = 0; m < kNumModulators; m++) {
					phaseIncrementModulator[m] = unisonParts[u].modulatorPhaseIncrement[m];
					if (phaseIncrementModulator[m] == 0xFFFFFFFF) {
						modulatorsActive[m] = false; // If frequency marked as too high
					}
				}

				if (overallPitchAdjust != kMaxSampleValue) {
					for (int32_t m = 0; m < kNumModulators; m++) {
						if (modulatorsActive[m]) {
							if (!adjustPitch(phaseIncrementModulator[m], overallPitchAdjust)) {
								modulatorsActive[m] = false;
							}
						}
					}
				}

				// Check if individual modulator pitches adjusted
				for (int32_t m = 0; m < kNumModulators; m++) {
					if (modulatorsActive[m]) {
						if (!adjustPitch(phaseIncrementModulator[m],
						                 paramFinalValues[params::LOCAL_MODULATOR_0_PITCH_ADJUST + m])) {
							modulatorsActive[m] = false;
						}
					}
				}

				int32_t* fmOscBuffer = oscBuffer;
				if (stereoUnison) {
					// buffer 0-1: stereo output, 2: modulators, 3: per-unison carriers
					fmOscBuffer = spareRenderingBuffer[3];
					memset(fmOscBuffer, 0, numSamples * sizeof(int32_t));
				}

				// Modulators
				if (modulatorsActive[1]) {

					// If special case where mod1 is modulating mod0 but mod0 is inactive, go away...
					if (sound.modulator1ToModulator0 && !modulatorsActive[0]) {
						goto noModulatorsActive;
					}

					// Render mod1
					renderSineWaveWithFeedback(spareRenderingBuffer[2], numSamples, &unisonParts[u].modulatorPhase[1],
					                           modulatorAmplitudeLastTime[1], phaseIncrementModulator[1],
					                           paramFinalValues[params::LOCAL_MODULATOR_1_FEEDBACK],
					                           &unisonParts[u].modulatorFeedback[1], false,
					                           modulatorAmplitudeIncrements[1]);

					// If mod1 is modulating mod0...
					if (sound.modulator1ToModulator0) {
						// .. render modulator0, receiving the FM from mod1
						renderFMWithFeedback(spareRenderingBuffer[2], numSamples, nullptr,
						                     &unisonParts[u].modulatorPhase[0], modulatorAmplitudeLastTime[0],
						                     phaseIncrementModulator[0],
						                     paramFinalValues[params::LOCAL_MODULATOR_0_FEEDBACK],
						                     &unisonParts[u].modulatorFeedback[0], modulatorAmplitudeIncrements[0]);
					}

					// Otherwise, so long as modulator0 is in fact active, render it separately and add it
					else if (modulatorsActive[0]) {
						renderSineWaveWithFeedback(
						    spareRenderingBuffer[2], numSamples, &unisonParts[u].modulatorPhase[0],
						    modulatorAmplitudeLastTime[0], phaseIncrementModulator[0],
						    paramFinalValues[params::LOCAL_MODULATOR_0_FEEDBACK], &unisonParts[u].modulatorFeedback[0],
						    true, modulatorAmplitudeIncrements[0]);
					}
				}
				else {
					if (modulatorsActive[0]) {
						renderSineWaveWithFeedback(
						    spareRenderingBuffer[2], numSamples, &unisonParts[u].modulatorPhase[0],
						    modulatorAmplitudeLastTime[0], phaseIncrementModulator[0],
						    paramFinalValues[params::LOCAL_MODULATOR_0_FEEDBACK], &unisonParts[u].modulatorFeedback[0],
						    false, modulatorAmplitudeIncrements[0]);
					}
					else {
noModulatorsActive:
						for (int32_t s = 0; s < kNumSources; s++) {
							if (sourceAmplitudes[s]) {
								renderSineWaveWithFeedback(
								    fmOscBuffer, numSamples, &unisonParts[u].sources[s].oscPos, sourceAmplitudesNow[s],
								    phaseIncrements[s], paramFinalValues[params::LOCAL_CARRIER_0_FEEDBACK + s],
								    &unisonParts[u].sources[s].carrierFeedback, true, sourceAmplitudeIncrements[s]);
							}
						}

						goto carriersDone;
					}
				}

				// Carriers
				for (int32_t s = 0; s < kNumSources; s++) {
					if (sourceAmplitudes[s]) {
						renderFMWithFeedbackAdd(
						    fmOscBuffer, numSamples, spareRenderingBuffer[2], &unisonParts[u].sources[s].oscPos,
						    sourceAmplitudesNow[s], phaseIncrements[s],
						    paramFinalValues[params::LOCAL_CARRIER_0_FEEDBACK + s],
						    &unisonParts[u].sources[s].carrierFeedback, sourceAmplitudeIncrements[s]);
					}
				}

carriersDone: {}
				if (stereoUnison) {
					// double up the temp buffer
					dsp::addPannedMonoToStereo(oscBuffer, fmOscBuffer, numSamples, unisonAmplitudeL, unisonAmplitudeR);
				}
			}
		}

skipUnisonPart: { } break; }

	case SynthMode::VIRTUAL_ANALOG:
		if (stereoUnison) {
			didStereoTempBuffer = true; // oscBuffer is always a stereo temp buffer
		}
		renderVirtualAnalog(sound, oscBuffer, numSamples, stereoUnison, overwriteOscBuffer, overallPitchAdjust,
		                    sourceAmplitudesNow, sourceAmplitudes, modulatorsActive, firstRender);
		break;

	case SynthMode::PHYSICAL:
		if (stereoUnison) {
			didStereoTempBuffer = true; // oscBuffer is always a stereo temp buffer
		}
		renderPhysical(sound, oscBuffer, numSamples, stereoUnison, overwriteOscBuffer, overallPitchAdjust,
		               sourceAmplitudesNow, sourceAmplitudes);
		break;

	case SynthMode::KEOS:
		// Unison is pinned to 1 in this mode (Sound::setSynthMode()), so stereoUnison can't be true here —
		// the stereo temp buffer is KEOS's own width path: the engine's side pair renders per channel
		if (keosWide) {
			didStereoTempBuffer = true; // oscBuffer is an interleaved stereo temp buffer
		}
		renderKeos(sound, oscBuffer, numSamples, keosWide, overwriteOscBuffer, overallPitchAdjust, sourceAmplitudesNow,
		           sourceAmplitudes);
		break;
	}

	const Sound::VoiceSaturation saturation = sound.voiceSaturation;

	// The level that goes on after the filters, ramped over the block. A low-pass that's wide open is only a gain,
	// which goes on here too rather than in a pass of its own, if the level has room for it (with no resonance the gain
	// is 2, so that's up to half of full scale)
	int32_t levelFrom = 0;
	int32_t levelIncrement = 0;
	if (synth_mode::appliesOverallAmplitudeAfterFilter(synthMode)) {
		levelFrom = overallOscAmplitudeLastTime;
		levelIncrement = overallOscillatorAmplitudeIncrement;
		const float gain = filterSet.leaveOutLPFGain(std::max(overallOscAmplitudeLastTime, overallOscAmplitude));
		if (gain != 1.f) {
			levelFrom = static_cast<int32_t>(static_cast<float>(overallOscAmplitudeLastTime) * gain);
			levelIncrement = deluge::divideBySmall(
			    static_cast<int32_t>(static_cast<float>(overallOscAmplitude) * gain) - levelFrom, numSamples);
		}
	}

	if (didStereoTempBuffer) {
		int32_t* const oscBufferEnd = oscBuffer + (numSamples << 1);
		// fold
		if (paramFinalValues[params::LOCAL_FOLD] > 0) {
			dsp::foldBufferPolyApproximation(oscBuffer, oscBufferEnd, paramFinalValues[params::LOCAL_FOLD]);
		}
		// Filters. A lowpass gate in the LPF slot is left to the output loop
		filterSet.renderLongStereo(oscBuffer, oscBufferEnd);

		// A lowpass gate: its stages run in the output loop, and its level is the VCA's ramp. A sound that clips runs
		// them in place, and then the clipping loop below, whose level ramp is the gate's
		bool lpgDone = false;
		if (lpgOn) [[unlikely]] {
			dsp::filter::lpg::Running lpg = filterSet.lpg().begin(numSamples);
			if (saturation == Sound::VoiceSaturation::OFF) {
				int32_t level = levelFromLPG ? levelFrom : dsp::filter::lpg::kOne;
				int32_t increment = levelFromLPG ? levelIncrement : 0;
				renderLPGStereo(oscBuffer, oscBufferEnd, reinterpret_cast<StereoSample*>(soundBuffer), lpg, level,
				                increment, doPanning, amplitudeL, amplitudeR);
				lpgDone = true;
			}
			else {
				dsp::filter::lpg::renderInPlace(oscBuffer, oscBufferEnd, lpg, true);
			}
			filterSet.lpg().end(lpg);
		}

		if (lpgDone) {}

		// No clipping, or the smooth saturation, which runs in place first, the VCA with it
		else if (saturation != Sound::VoiceSaturation::LEGACY) {
			bool applyAmplitude = synth_mode::appliesOverallAmplitudeAfterFilter(synthMode);
			if (saturation == Sound::VoiceSaturation::SMOOTH) {
				saturateSmoothly(sound, oscBuffer, numSamples, 2, applyAmplitude, levelFrom, levelIncrement);
				applyAmplitude = false;
			}

			int32_t const* __restrict__ oscBufferPos = oscBuffer; // For traversal
			StereoSample* __restrict__ outputSample = (StereoSample*)soundBuffer;
			int32_t overallOscAmplitudeNow = levelFrom;

			do {
				int32_t outputSampleL = *(oscBufferPos++);
				int32_t outputSampleR = *(oscBufferPos++);

				overallOscAmplitudeNow += levelIncrement;
				if (applyAmplitude) {
					outputSampleL = multiply_32x32_rshift32_rounded(outputSampleL, overallOscAmplitudeNow) << 1;
					outputSampleR = multiply_32x32_rshift32_rounded(outputSampleR, overallOscAmplitudeNow) << 1;
				}

				// Write to the output buffer, panning or not
				if (doPanning) {
					outputSample->addPannedStereo(outputSampleL, outputSampleR, amplitudeL, amplitudeR);
				}
				else {
					outputSample->addStereo(outputSampleL, outputSampleR);
				}

				outputSample++;
			} while (oscBufferPos != oscBufferEnd);
		}

		// Yes clipping
		else {

			int32_t const* __restrict__ oscBufferPos = oscBuffer; // For traversal
			StereoSample* __restrict__ outputSample = (StereoSample*)soundBuffer;
			int32_t overallOscAmplitudeNow = levelFrom;
			int32_t shiftAmount = sound.getShiftAmountForSaturation();

			do {
				int32_t outputSampleL = *(oscBufferPos++);
				int32_t outputSampleR = *(oscBufferPos++);

				overallOscAmplitudeNow += levelIncrement;
				if (synth_mode::appliesOverallAmplitudeAfterFilter(synthMode)) {
					outputSampleL = multiply_32x32_rshift32_rounded(outputSampleL, overallOscAmplitudeNow) << 1;
					outputSampleR = multiply_32x32_rshift32_rounded(outputSampleR, overallOscAmplitudeNow) << 1;
				}

				sound.saturate(&outputSampleL, &lastSaturationTanHWorkingValue[0], shiftAmount);
				sound.saturate(&outputSampleR, &lastSaturationTanHWorkingValue[1], shiftAmount);

				// Write to the output buffer, panning or not
				if (doPanning) {
					outputSample->addPannedStereo(outputSampleL, outputSampleR, amplitudeL, amplitudeR);
				}
				else {
					outputSample->addStereo(outputSampleL, outputSampleR);
				}

				outputSample++;
			} while (oscBufferPos != oscBufferEnd);
		}
	}
	else {
		/*
		do {
		    int32_t distanceToGoL = *oscBufferPos - hpfMem;
		    hpfMem += distanceToGoL >> 11;
		    *oscBufferPos -= hpfMem;

		} while (++oscBufferPos != oscBufferEnd);

		oscBufferPos = oscBuffer;
		*/

		int32_t* const oscBufferEnd = oscBuffer + numSamples;
		// wavefolding pre filter
		if (paramFinalValues[params::LOCAL_FOLD] > 0) {
			q31_t foldAmount = paramFinalValues[params::LOCAL_FOLD];

			dsp::foldBufferPolyApproximation(oscBuffer, oscBufferEnd, foldAmount);
		}

		// A lowpass gate in the LPF slot is left to the output loop
		filterSet.renderLong(oscBuffer, oscBufferEnd, numSamples);

		// A lowpass gate: its stages run in the output loop, and its level is the VCA's ramp (as stereo, above)
		bool lpgDone = false;
		if (lpgOn) [[unlikely]] {
			dsp::filter::lpg::Running lpg = filterSet.lpg().begin(numSamples);
			if (saturation == Sound::VoiceSaturation::OFF) {
				int32_t level = levelFromLPG ? levelFrom : dsp::filter::lpg::kOne;
				int32_t increment = levelFromLPG ? levelIncrement : 0;
				renderLPGMono(oscBuffer, oscBufferEnd, soundBuffer, lpg, level, increment, soundRenderingInStereo,
				              doPanning, amplitudeL, amplitudeR);
				lpgDone = true;
			}
			else {
				dsp::filter::lpg::renderInPlace(oscBuffer, oscBufferEnd, lpg, false);
			}
			filterSet.lpg().end(lpg);
		}

		if (lpgDone) {}

		// No clipping, or the smooth saturation, which runs in place first, the VCA with it
		else if (saturation != Sound::VoiceSaturation::LEGACY) {
			bool applyAmplitude = synth_mode::appliesOverallAmplitudeAfterFilter(synthMode);
			if (saturation == Sound::VoiceSaturation::SMOOTH) {
				saturateSmoothly(sound, oscBuffer, numSamples, 1, applyAmplitude, levelFrom, levelIncrement);
				applyAmplitude = false;
			}

			// The usual case: one channel at the voice's level
			if (applyAmplitude && !soundRenderingInStereo) {
				dsp::addVoice(oscBuffer, {soundBuffer, static_cast<size_t>(numSamples)}, levelFrom, levelIncrement);
			}
			else {
				int32_t const* __restrict__ oscBufferPos = oscBuffer; // For traversal
				int32_t* __restrict__ outputSample = soundBuffer;
				int32_t overallOscAmplitudeNow = levelFrom;

				do {
					int32_t output = *oscBufferPos;

					if (applyAmplitude) {
						overallOscAmplitudeNow += levelIncrement;
						output = multiply_32x32_rshift32_rounded(output, overallOscAmplitudeNow) << 1;
					}

					if (soundRenderingInStereo) {
						if (doPanning) {
							((StereoSample*)outputSample)->addPannedMono(output, amplitudeL, amplitudeR);
						}
						else {
							((StereoSample*)outputSample)->addMono(output);
						}
						outputSample += 2;
					}
					else {
						*outputSample += output;
						outputSample++;
					}
				} while (++oscBufferPos != oscBufferEnd);
			}
		}

		// Yes clipping
		else {
			int32_t const* __restrict__ oscBufferPos = oscBuffer; // For traversal
			int32_t* __restrict__ outputSample = soundBuffer;
			int32_t overallOscAmplitudeNow = levelFrom;

			auto clippingAmount = sound.getShiftAmountForSaturation();
			do {
				int32_t output = *oscBufferPos;

				if (synth_mode::appliesOverallAmplitudeAfterFilter(synthMode)) {
					overallOscAmplitudeNow += levelIncrement;
					output = multiply_32x32_rshift32_rounded(output, overallOscAmplitudeNow) << 1;
				}

				sound.saturate(&output, &lastSaturationTanHWorkingValue[0], clippingAmount);

				if (soundRenderingInStereo) {
					if (doPanning) {
						((StereoSample*)outputSample)->addPannedMono(output, amplitudeL, amplitudeR);
					}
					else {
						((StereoSample*)outputSample)->addMono(output);
					}
					outputSample += 2;
				}
				else {
					*outputSample += output;
					outputSample++;
				}
			} while (++oscBufferPos != oscBufferEnd);
		}
	}

renderingDone:

	for (int32_t s = 0; s < kNumSources; s++) {
		sourceAmplitudesLastTime[s] = sourceAmplitudes[s];
		sourceWaveIndexesLastTime[s] = paramFinalValues[params::LOCAL_OSC_A_WAVE_INDEX + s];
	}
	for (int32_t m = 0; m < kNumModulators; m++) {
		modulatorAmplitudeLastTime[m] = paramFinalValues[params::LOCAL_MODULATOR_0_VOLUME + m];
	}
	overallOscAmplitudeLastTime = overallOscAmplitude;

	return !unassignVoiceAfter;
}

bool Voice::areAllUnisonPartsInactive(ModelStackWithSoundFlags& modelStack) const {
	// If no noise-source, then it might be time to unassign the voice...
	if (!noteLocks.noiseEverActive(sound, modelStack.paramManager)) {

		// See if all unison parts are now inactive
		for (int32_t s = 0; s < kNumSources; s++) {
			if (!noteLocks.sourceEverActive(&modelStack, s)) {
				continue;
			}
			for (int32_t u = 0; u < ((Sound*)modelStack.modControllable)->numUnison; u++) {
				if (unisonParts[u].sources[s].active) {
					return false;
				}
			}
		}

		// If here, no parts active anymore!
		return true;
	}

	return false;
}

// Returns false if it takes us above 22.05kHz, in which case it doesn't return a valid value
bool Voice::adjustPitch(uint32_t& phaseIncrement, int32_t adjustment) {
	if (adjustment != kMaxSampleValue) {
		int32_t output = multiply_32x32_rshift32_rounded(phaseIncrement, adjustment);
		if (output >= (1 << 23)) {
			return false;
		}
		phaseIncrement = output << 8;
	}
	return true;
}

void Voice::renderSineWaveWithFeedback(int32_t* bufferStart, int32_t numSamples, uint32_t* phase, int32_t amplitude,
                                       uint32_t phaseIncrement, int32_t feedbackAmount, int32_t* lastFeedbackValue,
                                       bool add, int32_t amplitudeIncrement) {

	uint32_t phaseNow = *phase;
	*phase += phaseIncrement * numSamples;

	if (feedbackAmount) {
		int32_t amplitudeNow = amplitude;
		int32_t* thisSample = bufferStart;
		int32_t feedbackValue = *lastFeedbackValue;
		int32_t* bufferEnd = bufferStart + numSamples;
		do {
			amplitudeNow += amplitudeIncrement;
			int32_t feedback = multiply_32x32_rshift32(feedbackValue, feedbackAmount);

			// We do hard clipping of the feedback amount. Doing tanH causes aliasing - even if we used the anti-aliased
			// version. The hard clipping one sounds really solid.
			feedback = signed_saturate<22>(feedback);

			feedbackValue = dsp::SineOsc::doFMNew(phaseNow += phaseIncrement, feedback);

			if (add) {
				*thisSample = multiply_accumulate_32x32_rshift32_rounded(*thisSample, feedbackValue, amplitudeNow);
			}
			else {
				*thisSample = multiply_32x32_rshift32(feedbackValue, amplitudeNow);
			}
		} while (++thisSample != bufferEnd);

		*lastFeedbackValue = feedbackValue;
	}
	else {
		int32_t amplitudeNow = amplitude;
		int32_t* thisSample = bufferStart;
		int32_t* bufferEnd = bufferStart + numSamples;

		if (amplitudeIncrement) {
			do {
				int32x4_t sineValueVector = dsp::SineOsc::getSineVector(&phaseNow, phaseIncrement);

				int32x4_t amplitudeVector;
				for (int32_t i = 0; i < 4; i++) {
					amplitudeNow += amplitudeIncrement;
					amplitudeVector[i] = amplitudeNow >> 1;
				}

				int32x4_t resultValueVector = vqdmulhq_s32(amplitudeVector, sineValueVector);

				if (add) {
					int32x4_t existingBufferContents = vld1q_s32(thisSample);
					int32x4_t added = vaddq_s32(existingBufferContents, resultValueVector);
					vst1q_s32(thisSample, added);
				}
				else {
					vst1q_s32(thisSample, resultValueVector);
				}

				thisSample += 4;
			} while (thisSample < bufferEnd);
		}

		else {
			do {
				int32x4_t sineValueVector = dsp::SineOsc::getSineVector(&phaseNow, phaseIncrement);
				int32x4_t resultValueVector = vqrdmulhq_n_s32(sineValueVector, amplitudeNow >> 1);

				if (add) {
					int32x4_t existingBufferContents = vld1q_s32(thisSample);
					int32x4_t added = vaddq_s32(existingBufferContents, resultValueVector);
					vst1q_s32(thisSample, added);
				}
				else {
					vst1q_s32(thisSample, resultValueVector);
				}

				thisSample += 4;
			} while (thisSample < bufferEnd);
		}
	}
}

void Voice::renderFMWithFeedback(int32_t* bufferStart, int32_t numSamples, int32_t* fmBuffer, uint32_t* phase,
                                 int32_t amplitude, uint32_t phaseIncrement, int32_t feedbackAmount,
                                 int32_t* lastFeedbackValue, int32_t amplitudeIncrement) {

	uint32_t phaseNow = *phase;
	*phase += phaseIncrement * numSamples;

	if (feedbackAmount) {
		int32_t amplitudeNow = amplitude;
		int32_t* thisSample = bufferStart;
		int32_t* bufferEnd = bufferStart + numSamples;

		int32_t feedbackValue = *lastFeedbackValue;
		do {
			amplitudeNow += amplitudeIncrement;

			int32_t feedback = multiply_32x32_rshift32(feedbackValue, feedbackAmount);

			// We do hard clipping of the feedback amount. Doing tanH causes aliasing - even if we used the anti-aliased
			// version. The hard clipping one sounds really solid.
			feedback = signed_saturate<22>(feedback);

			uint32_t sum = (uint32_t)*thisSample + (uint32_t)feedback;

			feedbackValue = dsp::SineOsc::doFMNew(phaseNow += phaseIncrement, sum);
			*thisSample = multiply_32x32_rshift32(feedbackValue, amplitudeNow);
		} while (++thisSample != bufferEnd);

		*lastFeedbackValue = feedbackValue;
	}
	else {
		int32_t amplitudeNow = amplitude;
		int32_t* thisSample = bufferStart;
		int32_t* bufferEnd = bufferStart + numSamples;
		do {
			amplitudeNow += amplitudeIncrement;
			int32_t fmValue = dsp::SineOsc::doFMNew(phaseNow += phaseIncrement, *thisSample);
			*thisSample = multiply_32x32_rshift32(fmValue, amplitudeNow);
		} while (++thisSample != bufferEnd);
	}
}

void Voice::renderFMWithFeedbackAdd(int32_t* bufferStart, int32_t numSamples, int32_t* fmBuffer, uint32_t* phase,
                                    int32_t amplitude, uint32_t phaseIncrement, int32_t feedbackAmount,
                                    int32_t* lastFeedbackValue, int32_t amplitudeIncrement) {

	uint32_t phaseNow = *phase;
	*phase += phaseIncrement * numSamples;

	if (feedbackAmount) {
		int32_t amplitudeNow = amplitude;
		int32_t* thisSample = bufferStart;
		int32_t* fmSample = fmBuffer;
		int32_t* bufferEnd = bufferStart + numSamples;

		int32_t feedbackValue = *lastFeedbackValue;
		do {
			amplitudeNow += amplitudeIncrement;

			int32_t feedback = multiply_32x32_rshift32(feedbackValue, feedbackAmount);

			// We do hard clipping of the feedback amount. Doing tanH causes aliasing - even if we used the anti-aliased
			// version. The hard clipping one sounds really solid.
			feedback = signed_saturate<22>(feedback);

			uint32_t sum = (uint32_t)*(fmSample++) + (uint32_t)feedback;

			feedbackValue = dsp::SineOsc::doFMNew(phaseNow += phaseIncrement, sum);
			*thisSample = multiply_accumulate_32x32_rshift32_rounded(*thisSample, feedbackValue, amplitudeNow);
		} while (++thisSample != bufferEnd);

		*lastFeedbackValue = feedbackValue;
	}
	else {
		int32_t amplitudeNow = amplitude;
		int32_t* thisSample = bufferStart;
		int32_t* bufferEnd = bufferStart + numSamples;
		uint32_t* fmSample = (uint32_t*)fmBuffer;
		int32_t* bufferPreEnd = bufferEnd - 4;

		uint32x4_t phaseVector;
		for (int32_t i = 0; i < 4; i++) {
			phaseNow += phaseIncrement;
			phaseVector[i] = phaseNow;
		}

		uint32x4_t phaseIncrementVector = vdupq_n_u32(phaseIncrement << 2);

		if (amplitudeIncrement) {
			while (true) {
				uint32x4_t phaseShift = vld1q_u32(fmSample);
				int32x4_t sineValueVector = dsp::SineOsc::doFMVector(phaseVector, phaseShift);

				int32x4_t amplitudeVector;
				for (int32_t i = 0; i < 4; i++) {
					amplitudeNow += amplitudeIncrement;
					amplitudeVector[i] = amplitudeNow >> 1;
				}

				int32x4_t resultValueVector = vqdmulhq_s32(amplitudeVector, sineValueVector);

				int32x4_t existingBufferContents = vld1q_s32(thisSample);
				int32x4_t added = vaddq_s32(existingBufferContents, resultValueVector);
				vst1q_s32(thisSample, added);

				if (thisSample >= bufferPreEnd) {
					break;
				}

				thisSample += 4;
				fmSample += 4;
				phaseVector = vaddq_u32(phaseVector, phaseIncrementVector);
			}
		}

		else {
			while (true) {
				uint32x4_t phaseShift = vld1q_u32(fmSample);
				int32x4_t sineValueVector = dsp::SineOsc::doFMVector(phaseVector, phaseShift);

				int32x4_t resultValueVector = vqrdmulhq_n_s32(sineValueVector, amplitudeNow >> 1);

				int32x4_t existingBufferContents = vld1q_s32(thisSample);
				int32x4_t added = vaddq_s32(existingBufferContents, resultValueVector);
				vst1q_s32(thisSample, added);

				if (thisSample >= bufferPreEnd) {
					break;
				}

				thisSample += 4;
				fmSample += 4;
				phaseVector = vaddq_u32(phaseVector, phaseIncrementVector);
			}
		}
	}
}

// This function renders all unison for a source/oscillator. Amplitude and the incrementing thereof is done
// independently for each unison, despite being the same for all of them, and you might be wondering why this is. Yes in
// the case of an 8-unison sound it'd work out slightly better to apply amplitude to all unison together, but here's why
// this just generally isn't all that advantageous:
//	-	Doing it separately for each unison, as we are, means each unison of *both* sources can just sum itself directly
// onto the buffer for the whole Voice, or in special cases the Sound, 		which only had to be wiped clean once. But
// applying amplitude to the combined unisons of one source would mean we'd need to clear a buffer for that source, then
// render our 		potentially just one unison into that (summing to the buffer's existing contents), then as amplitude
// is applied to the buffer, we'd write the output of that into the 		Voice buffer (summing to its contents too).
// So basically an extra level of summing and clearing would have to happen, in addition to the extra copying which is
// obvious. 	-	And you might be thinking that for oscillator sync this would work well, because it already applies
// amplitude in a separate step after rendering the wave. 		But no - a key part of why this works well as it is is
// that the summing between unisons only happens along with that amplitude-application, after the initial wave render
// has finished chopping around the contents of its buffer. Having that summed into an all-unison buffer would still
// require an additional copying(summing) step, 		and we might as well just apply amplitude while that's
// happening, which is exactly how it is currently.

void Voice::renderBasicSource(Sound& sound, ParamManagerForTimeline* paramManager, int32_t s,
                              int32_t* __restrict__ oscBuffer, int32_t numSamples, bool stereoBuffer,
                              int32_t sourceAmplitude, bool* __restrict__ unisonPartBecameInactive,
                              int32_t overallPitchAdjust, bool doOscSync, uint32_t* __restrict__ oscSyncPos,
                              uint32_t* __restrict__ oscSyncPhaseIncrements, int32_t amplitudeIncrement,
                              uint32_t* __restrict__ getPhaseIncrements, bool getOutAfterPhaseIncrements,
                              int32_t waveIndexIncrement) {

	GeneralMemoryAllocator::get().checkStack("Voice::renderBasicSource");

	// For each unison part
	for (int32_t u = 0; u < sound.numUnison; u++) {

		VoiceUnisonPartSource* voiceUnisonPartSource = &unisonParts[u].sources[s];

		// Samples may become inactive
		if (!voiceUnisonPartSource->active) {
			continue;
		}

		if (false) {
instantUnassign:

#ifdef TEST_SAMPLE_LOOP_POINTS
			FREEZE_WITH_ERROR("YEP");
#endif

			*unisonPartBecameInactive = true;
			voiceUnisonPartSource->unassign(false);
			continue;
		}

		uint32_t phaseIncrement = voiceUnisonPartSource->phaseIncrementStoredValue;

		// Overall pitch adjustment
		if (!adjustPitch(phaseIncrement, overallPitchAdjust)) {

pitchTooHigh:
			if (getPhaseIncrements) {
				getPhaseIncrements[u] = 0;
			}
			continue;
		}

		// Individual source pitch adjustment
		if (!adjustPitch(phaseIncrement, paramFinalValues[params::LOCAL_OSC_A_PITCH_ADJUST + s])) {
			goto pitchTooHigh;
		}

		if (getPhaseIncrements) {
			getPhaseIncrements[u] = phaseIncrement;

			if (getOutAfterPhaseIncrements) {
				voiceUnisonPartSource->oscPos += phaseIncrement * numSamples;
				continue;
			}
		}

		bool stereoUnison = sound.unisonStereoSpread && sound.numUnison > 1 && stereoBuffer;
		int32_t amplitudeL = stereoUnison ? sound.unisonAmplitudeL[u] : 1073741823;
		int32_t amplitudeR = stereoUnison ? sound.unisonAmplitudeR[u] : 1073741823;
		// used if mono source but stereoUnison active

		// If sample...
		if (sound.sources[s].oscType == OscType::SAMPLE) {

			Sample* sample = (Sample*)guides[s].audioFileHolder->audioFile;
			VoiceSample* voiceSample = voiceUnisonPartSource->voiceSample;

			int32_t numChannels = (sample->numChannels == 2) ? 2 : 1;

#ifdef TEST_SAMPLE_LOOP_POINTS
			if (!(getNoise() >> 19)) {
				// D_PRINTLN("random change");

				int32_t r = getRandom255();

				if (r < 128) {
					sound.guides[s].timeStretchAmount = (getRandom255() % 24) - 12;
				}

				else {
					if ((guides[s].audioFileHolder->transpose || guides[s].audioFileHolder->cents)
					    && getRandom255() < 128) {
						guides[s].audioFileHolder->transpose = 0;
						guides[s].audioFileHolder->setCents(0);
					}

					else {
						guides[s].audioFileHolder->transpose = (int32_t)(getRandom255() % 24) - 12;
						guides[s].audioFileHolder->setCents((int32_t)(getRandom255() % 100) - 50);
					}

					sound.recalculateAllVoicePhaseIncrements(paramManager);
				}

				// D_PRINTLN("end random change");
			}
#endif

			// First figure out the time-stretching amount

			int32_t pitchAdjustNeutralValue = ((SampleHolder*)guides[s].audioFileHolder)->neutralPhaseIncrement;
			uint32_t timeStretchRatio;
			uint32_t noteLengthInSamples;

			bool stillOk = voiceUnisonPartSource->getPitchAndSpeedParams(&sound.sources[s], &guides[s], &phaseIncrement,
			                                                             &timeStretchRatio, &noteLengthInSamples);
			if (!stillOk) {
				goto instantUnassign;
			}

			// If user unmuted mid-note...
			bool tryToStartMidNote = voiceSample->pendingSamplesLate;
			if (tryToStartMidNote) [[unlikely]] {

				int32_t rawSamplesLate;

				// Synced / STRETCH - it's super easy.
				if (sound.sources[s].repeatMode == SampleRepeatMode::STRETCH) {
					rawSamplesLate = guides[s].getSyncedNumSamplesIn();
				}

				// Or, normal - it needs a bit more explanation.
				else {
					// We have to ignore any pitch modulation, aka the "patched" value for phaseIncrement: we have to
					// use phaseIncrementStoredValue instead, which is the pre-modulation/patching value. But we also
					// have to forget about the timeStretchRatio we calculated above with the call to
					// getPitchAndSpeedParams(), and instead calculate a special version of this with this call to
					// getSpeedParamForNoSyncing(), which is what getPitchAndSpeedParams() itself calls when not in
					// STRETCH mode, which we've already determined we're not in, and crucially pass it the not-patched
					// voiceUnisonPartSource->phaseIncrementStoredValue. This fix was done in September 2020 after bug
					// report from Clyde.
					uint32_t timeStretchRatioWithoutModulation = voiceUnisonPartSource->getSpeedParamForNoSyncing(
					    &sound.sources[s], voiceUnisonPartSource->phaseIncrementStoredValue,
					    ((SampleHolder*)guides[s].audioFileHolder)->neutralPhaseIncrement);

					// Cool, so now we've got phaseIncrement and timeStretchRatio equivalent values which will indicate
					// our correct play position into the sample regardless of pitch modulation (almost always vibrato).
					rawSamplesLate =
					    ((((uint64_t)voiceSample->pendingSamplesLate * voiceUnisonPartSource->phaseIncrementStoredValue)
					      >> 24)
					     * timeStretchRatioWithoutModulation)
					    >> 24;
				}

				LateStartAttemptStatus result = voiceSample->attemptLateSampleStart(&guides[s], sample, rawSamplesLate,
				                                                                    getPriorityRating(), numSamples);

				if (result == LateStartAttemptStatus::FAILURE) {
					goto instantUnassign;
				}
				else if (result == LateStartAttemptStatus::WAIT) {
					continue;
				}
				// Otherwise, it started fine!
			}

			LoopType loopingType = guides[s].getLoopingType(sound.sources[s]);

			int32_t interpolationBufferSize;

			// If pitch adjustment...
			if (phaseIncrement != kMaxSampleValue) {

				// Work out what quality we're going to do that at
				interpolationBufferSize = sound.sources[s].sampleControls.getInterpolationBufferSize(phaseIncrement);

				// And if first render, and other conditions met, see if we can use cache.
				// It may seem like it'd be a good idea to try and set this up on note-on, rather than here in the
				// rendering routine, but I tried that and the fact is that it means a bunch of extra computation has to
				// happen to work out pitch and timestretch there as well as here (where it'll be worked out anyway),
				// including checking the result of patching / modulation (and we *do* allow caching where, say,
				// velocity or note is affecting pitch), and stretch-syncing.
				if (!voiceSample->doneFirstRenderYet && !tryToStartMidNote
				    && portaEnvelopePos == 0xFFFFFFFF) { // No porta

					// The cache is recorded in one direction only, and a cached loop would just jump, without the
					// crossfade
					if (guides[s].pingpongAllowed
					    || (sound.sources[s].loopCrossfadeMs && loopingType != LoopType::NONE)) {
						goto dontUseCache;
					}

					// If looping, make sure the loop isn't too short. If so, caching just wouldn't sound good /
					// accurate
					if (loopingType != LoopType::NONE) {
						SampleHolderForVoice* holder = (SampleHolderForVoice*)guides[s].audioFileHolder;
						int32_t loopStart = holder->loopStartPos ? holder->loopStartPos : holder->startPos;
						int32_t loopEnd = holder->loopEndPos ? holder->loopEndPos : holder->endPos;

						int32_t loopLength = loopEnd - loopStart;
						loopLength = std::abs(loopLength);
						uint64_t phaseIncrementTimesTimeStretchRatio =
						    ((uint64_t)(uint32_t)phaseIncrement * (uint32_t)timeStretchRatio) >> 24;
						int32_t loopLengthCached =
						    ((uint64_t)(uint32_t)loopLength << 24) / phaseIncrementTimesTimeStretchRatio;
						if (loopLengthCached < 2205) {
							goto dontUseCache; // Limit is 50mS i.e. 20hZ
						}
					}

					// If no changeable sources patched to pitch...
					for (int32_t c = 0; c < paramManager->getPatchCableSet()->numUsablePatchCables; c++) {
						PatchCable* cable = &paramManager->getPatchCableSet()->patchCables[c];

						// If it's going to pitch...
						if (cable->destinationParamDescriptor.isSetToParamWithNoSource(params::LOCAL_PITCH_ADJUST)
						    || cable->destinationParamDescriptor.isSetToParamWithNoSource(
						        params::LOCAL_OSC_A_PITCH_ADJUST + s)) {

							// And if it's an envelope or LFO or random...
							if (cable->from == PatchSource::ENVELOPE_0 || cable->from == PatchSource::ENVELOPE_1
							    || cable->from == PatchSource::LFO_GLOBAL_1 || cable->from == PatchSource::LFO_LOCAL_1
							    || cable->from == PatchSource::LFO_GLOBAL_2 || cable->from == PatchSource::LFO_LOCAL_2
							    || cable->from == PatchSource::RANDOM) {
								goto dontUseCache;
							}

							else if (cable->from == PatchSource::AFTERTOUCH) {
								if (sourceValues[util::to_underlying(PatchSource::AFTERTOUCH)]) {
									goto dontUseCache;
								}
							}

							// TODO: probably need to check for X and Y modulation sources here too...

							else if (cable->from == PatchSource::SIDECHAIN) {
								if (sound.globalSourceValues[util::to_underlying(PatchSource::SIDECHAIN)]) {
									goto dontUseCache;
								}
							}
						}
					}

					{
						// If still here, we can use cache
						bool everythingOk = voiceSample->possiblySetUpCache(
						    &sound.sources[s].sampleControls, &guides[s], phaseIncrement, timeStretchRatio,
						    getPriorityRating(), loopingType);
						if (!everythingOk) {
							goto instantUnassign;
						}
					}

dontUseCache: {}
				}
			}

			int32_t* renderBuffer = oscBuffer;

			if (stereoUnison) [[unlikely]] {
				// TODO: I first wanted to integrate this with voiceSample->render()'s own
				// amplitude control but it is just too complex - multiple copies of
				// the amp logic depending if caching is used or not, timestretching or not,
				// for now settle for "don't pay what you don't use", i e no extra copies/maths
				// if you don't use unison stereo on a sample - bfredl
				renderBuffer = spareRenderingBuffer[2]; // note: 2 and 3 are used
				// Only clear what render() can touch: numSamples frames, rounded up to a vector of 4
				memset(renderBuffer, 0, numChannels * ((numSamples + 3) & ~3) * sizeof(int32_t));
			}

			// We no longer do caching when there's just time stretching with no pitch adjustment, because the time
			// stretching algorithm is so efficient, playing back the cache is hardly any faster than just doing the
			// time stretching (once perc info has been cached) - and, crucially, creating / writing to the cache in the
			// first place is quite inefficient when time stretching, because when we're not writing to the cache, that
			// allows us to do a special optimization not otherwise available (that is, combining the amplitude
			// increments for the hop crossfades with the overall voice ones, and having multiple crossfading hops write
			// directly to the osc buffer).

			bool stillActive = voiceSample->render(
			    &guides[s], renderBuffer, numSamples, sample, numChannels, loopingType, phaseIncrement,
			    timeStretchRatio, sourceAmplitude, amplitudeIncrement, interpolationBufferSize,
			    sound.sources[s].sampleControls.interpolationMode, getPriorityRating(),
			    (sound.sources[s].loopCrossfadeMs * sample->sampleRate) / 1000);

			if (stereoUnison) {
				if (numChannels == 2) {
					dsp::addPannedStereoToStereo(oscBuffer, renderBuffer, numSamples, amplitudeL, amplitudeR);
				}
				else {
					dsp::addPannedMonoToStereo(oscBuffer, renderBuffer, numSamples, amplitudeL, amplitudeR);
				}
			}

			if (!stillActive) {
				goto instantUnassign;
			}
		}

		// Or echoing input
		else if (sound.sources[s].oscType == OscType::INPUT_L || sound.sources[s].oscType == OscType::INPUT_R
		         || sound.sources[s].oscType == OscType::INPUT_STEREO) {

			VoiceUnisonPartSource* source = &unisonParts[u].sources[s];
			OscType inputTypeNow = sound.sources[s].oscType;
			// If pitch shifting and we weren't previously...
			if (phaseIncrement != kMaxSampleValue) {

				if (!source->livePitchShifter) {

					if (inputTypeNow == OscType::INPUT_STEREO && !AudioEngine::lineInPluggedIn
					    && !AudioEngine::micPluggedIn) {
						inputTypeNow = OscType::INPUT_L;
					}

					LiveInputBuffer* liveInputBuffer = AudioEngine::getOrCreateLiveInputBuffer(inputTypeNow, true);

					if (liveInputBuffer) {

						void* memory = GeneralMemoryAllocator::get().allocMaxSpeed(sizeof(LivePitchShifter));

						if (memory) {
							source->livePitchShifter = new (memory) LivePitchShifter(inputTypeNow, phaseIncrement);
							D_PRINTLN("start pitch shifting");
						}
					}
				}
			}

			// If not pitch shifting and we were previously...
			else {
				if (source->livePitchShifter && source->livePitchShifter->mayBeRemovedWithoutClick()) {
					D_PRINTLN("stop pitch shifting");
					source->livePitchShifter->~LivePitchShifter();
					delugeDealloc(source->livePitchShifter);
					source->livePitchShifter = nullptr;
				}
			}

			// Yes pitch shifting
			if (source->livePitchShifter) {
				int32_t interpolationBufferSize =
				    sound.sources[s].sampleControls.getInterpolationBufferSize(phaseIncrement);

				// With unison stereo spread, oscBuffer is an interleaved stereo buffer. A mono input must be rendered
				// to a temporary mono buffer first and then panned across it, otherwise the mono render would write
				// into the interleaved buffer as if it were mono and produce noise.
				if (stereoUnison && source->livePitchShifter->numChannels == 1) {
					int32_t* renderBuffer = spareRenderingBuffer[2];
					memset(renderBuffer, 0, numSamples * sizeof(int32_t));

					source->livePitchShifter->render(renderBuffer, numSamples, phaseIncrement, sourceAmplitude,
					                                 amplitudeIncrement, interpolationBufferSize);

					dsp::addPannedMonoToStereo(oscBuffer, renderBuffer, numSamples, amplitudeL, amplitudeR);
				}
				else {
					source->livePitchShifter->render(oscBuffer, numSamples, phaseIncrement, sourceAmplitude,
					                                 amplitudeIncrement, interpolationBufferSize);
				}
			}

			// No pitch shifting
			else {

				int32_t* __restrict__ oscBufferPos = oscBuffer;
				int32_t const* __restrict__ inputReadPos = (int32_t const*)AudioEngine::i2sRXBufferPos;
				int32_t sourceAmplitudeThisUnison = sourceAmplitude;
				int32_t amplitudeIncrementThisUnison = amplitudeIncrement;

				// Just left, or just right, or if (stereo but there's only the internal, mono mic)
				if (sound.sources[s].oscType != OscType::INPUT_STEREO
				    || (!AudioEngine::lineInPluggedIn && !AudioEngine::micPluggedIn)) {

					int32_t channelOffset;
					// If right, but not internal mic
					if (sound.sources[s].oscType == OscType::INPUT_R
					    && (AudioEngine::lineInPluggedIn || AudioEngine::micPluggedIn)) {
						channelOffset = 1;

						// Or if left or using internal mic
					}
					else {
						channelOffset = 0;
					}

					int32_t sourceAmplitudeNow = sourceAmplitudeThisUnison;

					// With unison stereo spread, oscBuffer is an interleaved stereo buffer and each unison part is
					// panned across it.
					if (stereoUnison) {
						int32_t const* const oscBufferEnd = oscBuffer + numSamples * 2;
						do {
							sourceAmplitudeNow += amplitudeIncrement;

							int32_t sample = multiply_32x32_rshift32(inputReadPos[channelOffset], sourceAmplitudeNow)
							                 << 4;
							*(oscBufferPos++) += multiply_32x32_rshift32(sample, amplitudeL) << 2;
							*(oscBufferPos++) += multiply_32x32_rshift32(sample, amplitudeR) << 2;

							inputReadPos += NUM_MONO_INPUT_CHANNELS;
							if (inputReadPos >= getRxBufferEnd()) {
								inputReadPos -= SSI_RX_BUFFER_NUM_SAMPLES * NUM_MONO_INPUT_CHANNELS;
							}
						} while (oscBufferPos != oscBufferEnd);
					}
					else {
						int32_t const* const oscBufferEnd = oscBuffer + numSamples;
						do {
							sourceAmplitudeNow += amplitudeIncrement;

							// Mono / left channel (or stereo condensed to mono)
							*(oscBufferPos++) +=
							    multiply_32x32_rshift32(inputReadPos[channelOffset], sourceAmplitudeNow) << 4;

							inputReadPos += NUM_MONO_INPUT_CHANNELS;
							if (inputReadPos >= getRxBufferEnd()) {
								inputReadPos -= SSI_RX_BUFFER_NUM_SAMPLES * NUM_MONO_INPUT_CHANNELS;
							}
						} while (oscBufferPos != oscBufferEnd);
					}
				}

				// Stereo
				else {

					int32_t numChannelsAfterCondensing = stereoBuffer ? 2 : 1;

					int32_t const* const oscBufferEnd = oscBuffer + numSamples * numChannelsAfterCondensing;

					int32_t sourceAmplitudeNow = sourceAmplitudeThisUnison;
					do {
						sourceAmplitudeNow += amplitudeIncrement;

						int32_t sampleL = inputReadPos[0];
						int32_t sampleR = inputReadPos[1];

						// If condensing to mono, do that now
						if (!stereoBuffer) {
							sampleL = ((sampleL >> 1) + (sampleR >> 1));
						}

						// Mono / left channel (or stereo condensed to mono)
						*(oscBufferPos++) += multiply_32x32_rshift32(sampleL, sourceAmplitudeNow) << 4;

						// Right channel
						if (stereoBuffer) {
							*(oscBufferPos++) += multiply_32x32_rshift32(sampleR, sourceAmplitudeNow) << 4;
						}

						inputReadPos += NUM_MONO_INPUT_CHANNELS;
						if (inputReadPos >= getRxBufferEnd()) {
							inputReadPos -= SSI_RX_BUFFER_NUM_SAMPLES * NUM_MONO_INPUT_CHANNELS;
						}
					} while (oscBufferPos != oscBufferEnd);
				}
			}
		}
		else if (sound.sources[s].oscType == OscType::DX7) {
			static int32_t uniBuf[DX_MAX_N] __attribute__((aligned(CACHE_LINE_SIZE)));
			memset(uniBuf, 0, sizeof uniBuf);

			// TODO: 1. use existing int log function?
			//       2. going from phase to logs (and then let MSFA turn those logs into phase again) is sus af
			//         rework MSFA to use our phase incerements directly?
			int logpitch = (int)(log2f(phaseIncrement) * (1 << 24));
			int adjpitch = logpitch - 278023814;

			DxPatch* patch = sound.sources[s].ensureDxPatch();
			if (patch == nullptr) {
				goto instantUnassign;
			}
			DxVoiceCtrl ctrl{};
			ctrl.ampmod = paramFinalValues[params::LOCAL_OSC_A_PHASE_WIDTH + s] >> 13;
			// ctrl.ratemod = paramFinalValues[params::LOCAL_CARRIER_0_FEEDBACK + s] >> 16;
			if (sound.sources[s].dxPatchChanged) {
				unisonParts[u].sources[s].dxVoice->update(*patch, noteCodeAfterArpeggiation);
			}
			bool active = unisonParts[u].sources[s].dxVoice->compute(uniBuf, numSamples, adjpitch, patch, &ctrl);
			if (!active) {
				goto instantUnassign;
			}

			int32_t sourceAmplitudeNow = sourceAmplitude;
			if (stereoUnison) {
				for (int i = 0; i < numSamples; i++) {
					sourceAmplitudeNow += amplitudeIncrement;
					int amplified = multiply_32x32_rshift32(uniBuf[i], sourceAmplitudeNow) << 6;
					oscBuffer[(i << 1)] += multiply_32x32_rshift32(amplified, amplitudeL) << 2;
					oscBuffer[(i << 1) + 1] += multiply_32x32_rshift32(amplified, amplitudeR) << 2;
				}
			}
			else {
				for (int i = 0; i < numSamples; i++) {
					sourceAmplitudeNow += amplitudeIncrement;
					oscBuffer[i] += multiply_32x32_rshift32(uniBuf[i], sourceAmplitudeNow) << 6;
				}
			}

			// Or regular wave
		}
		else [[likely]] {
			uint32_t oscSyncPosThisUnison;
			uint32_t oscSyncPhaseIncrementsThisUnison;
			uint32_t oscRetriggerPhase =
			    sound.oscRetriggerPhase[s]; // Yes we might need this even if not doing osc sync.

			// If doing osc sync
			if (doOscSync) {

				// If freq too high...
				if (!oscSyncPhaseIncrements[u]) {
					continue;
				}

				oscSyncPosThisUnison = oscSyncPos[u];
				oscSyncPhaseIncrementsThisUnison = oscSyncPhaseIncrements[u];
			}

			int32_t* renderBuffer = oscBuffer;

			if (stereoBuffer) {
				renderBuffer = spareRenderingBuffer[2];
				// renderOsc() accumulates in vectors of 4, so clear numSamples rounded up to that
				memset(renderBuffer, 0, ((numSamples + 3) & ~3) * sizeof(int32_t));
			}

			int32_t* oscBufferEnd =
			    renderBuffer + numSamples; // TODO: we don't really want to be calculating this so early do we?

			// Work out pulse width
			uint32_t pulseWidth = (uint32_t)lshiftAndSaturate<1>(paramFinalValues[params::LOCAL_OSC_A_PHASE_WIDTH + s]);

			// The wave table is only consumed by renderOsc when oscType == WAVETABLE. Basic
			// oscillators (SAW/SQUARE/SINE/...) have no audio file, so audioFileHolder is null — don't
			// dereference it. (On hardware the null read landed in mapped low memory and the value was
			// ignored for non-wavetable types; the host faults on the unmapped read.)
			WaveTable* waveTable = guides[s].audioFileHolder != nullptr
			                           ? static_cast<WaveTable*>(guides[s].audioFileHolder->audioFile)
			                           : nullptr;
			dsp::Oscillator::renderOsc(sound.sources[s].oscType, sourceAmplitude, renderBuffer, oscBufferEnd,
			                           numSamples, phaseIncrement, pulseWidth, &unisonParts[u].sources[s].oscPos, true,
			                           amplitudeIncrement, doOscSync, oscSyncPosThisUnison,
			                           oscSyncPhaseIncrementsThisUnison, oscRetriggerPhase, waveIndexIncrement,
			                           sourceWaveIndexesLastTime[s], waveTable, &unisonParts[u].sources[s].oscAux);

			if (stereoBuffer) {
				dsp::addPannedMonoToStereo(oscBuffer, renderBuffer, numSamples, amplitudeL, amplitudeR);
			}
		}
	}
}

bool Voice::doFastRelease(uint32_t releaseIncrement) {
	filterSet.lpg().cutTail();
	if (doneFirstRender) {
		envelopes[0].unconditionalRelease(EnvelopeStage::FAST_RELEASE, releaseIncrement);
		return true;
	}

	// Or if first render not done yet, we actually don't want to hear anything at all, so just unassign it
	else {
		return false;
	}
}

bool Voice::speedUpRelease(uint32_t minFastReleaseIncrement) {
	if (!doneFirstRender) {
		return false;
	}
	filterSet.lpg().cutTail();

	auto stage = envelopes[0].state;
	if (stage == EnvelopeStage::RELEASE) {
		auto currentRelease = paramFinalValues[params::LOCAL_ENV_0_RELEASE];
		envelopes[0].unconditionalRelease(EnvelopeStage::FAST_RELEASE,
		                                  std::max<uint32_t>(currentRelease * 2, minFastReleaseIncrement));
		return true;
	}
	else if (stage == EnvelopeStage::FAST_RELEASE) {
		auto currentRelease = envelopes[0].fastReleaseIncrement;
		envelopes[0].unconditionalRelease(EnvelopeStage::FAST_RELEASE,
		                                  std::max<uint32_t>(currentRelease * 2, minFastReleaseIncrement));
		return true;
	}

	// Cull-driven release must not inherit a patch's long musical release, or culled voices can stack up.
	else {
		envelopes[0].unconditionalRelease(EnvelopeStage::FAST_RELEASE, minFastReleaseIncrement);
		return true;
	}
}

bool Voice::doImmediateRelease() {
	filterSet.lpg().cutTail();
	if (doneFirstRender) {
		envelopes[0].unconditionalOff();
		return true;
	}

	// Or if first render not done yet, we actually don't want to hear anything at all, so just unassign it
	return false;
}

bool Voice::hasReleaseStage() {
	return (paramFinalValues[params::LOCAL_ENV_0_RELEASE] <= 18359);
}

// if more added, need to change the shifts around
static_assert(kNumEnvelopeStages < 8, "Too many envelope stages");
static_assert(kNumVoicePriorities < 4, "Too many priority options");

// Higher numbers are lower priority. 1 is top priority. Will never return 0, because nextVoiceState starts at 1
uint32_t Voice::getPriorityRating() const {
	return
	    // Bits 30-31 - manual priority setting
	    ((uint32_t)(3 - util::to_underlying(sound.voicePriority)) << 30)

	    // Bits 27-29 - how many voices that Sound has
	    // - that one really does need to go above state, otherwise "once" samples can still cut out synth drones.
	    // In a perfect world, culling for the purpose of "soliciting" a Voice would also count the new Voice being
	    // solicited, preferring to cut out that same Sound's old, say, one Voice, than another Sound's only Voice
	    + ((uint32_t)std::min<size_t>(sound.numActiveVoices(), 7) << 27)

	    // Bits 24-26 - envelope state
	    + ((uint32_t)envelopes[0].state << 24)

	    // Bits  0-23 - time entered
	    + ((uint32_t)(-envelopes[0].timeEnteredState) & (0xFFFFFFFF >> 8));
}
