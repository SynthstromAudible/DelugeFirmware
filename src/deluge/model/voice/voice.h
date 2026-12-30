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

#pragma once

#include "definitions_cxx.hpp"
#include "dsp/filter/filter_set.h"
#include "dsp/keos/keos_engine.h"
#include "model/voice/paired_source_controls.h"
#include "model/voice/physical_memory.h"
#include "model/voice/voice_note_locks.h"
#include "model/voice/voice_sample_playback_guide.h"
#include "model/voice/voice_unison_part.h"
#include "modulation/envelope.h"
#include "modulation/lfo.h"
#include "modulation/params/param.h"
#include "modulation/patch/patcher.h"
#include <bitset>
#include <compare>
#include <memory>

class StereoSample;
class ModelStackWithSoundFlags;
using namespace deluge;
class Voice final {
public:
	Voice(Sound& sound);
	~Voice() { setAsUnassigned(nullptr); }
	Patcher patcher;

	// Stores all oscillator positions and stuff, for each Source within each Unison too
	std::array<VoiceUnisonPart, kMaxNumVoicesUnison> unisonParts;

	// Stores overall info on each Source (basically just sample memory bounds), for the play-through associated with
	// this Voice right now.
	std::array<VoiceSamplePlaybackGuide, kNumSources> guides;

	Sound& sound; // This is a reference to the Sound that owns this Voice

	///
	/// This is just for the *local* params, specific to this Voice only
	///
	std::array<int32_t, deluge::modulation::params::LOCAL_LAST> paramFinalValues;

	// At the start of this list are local copies of the "global" ones. It's cheaper to copy them here than to pick and
	// choose where the Patcher looks for them
	std::array<int32_t, kNumPatchSources> sourceValues;

	std::bitset<kNumExpressionDimensions> expressionSourcesCurrentlySmoothing;
	std::bitset<kNumExpressionDimensions> expressionSourcesFinalValueChanged;
	std::array<int32_t, kNumExpressionDimensions> localExpressionSourceValuesBeforeSmoothing;

	std::array<Envelope, kNumEnvelopes> envelopes;
	LFO lfo2;
	LFO lfo4;

	dsp::filter::FilterSet filterSet;

	// Contains what used to be called noteCodeBeforeArpeggiation, and fromMIDIChannel
	std::array<int32_t, 2> inputCharacteristics;
	int32_t noteCodeAfterArpeggiation;

	uint32_t portaEnvelopePos;
	int32_t portaEnvelopeMaxAmplitude;

	std::array<uint32_t, 2> lastSaturationTanHWorkingValue;

	int32_t overallOscAmplitudeLastTime;
	std::array<int32_t, kNumSources> sourceAmplitudesLastTime;
	std::array<int32_t, kNumModulators> modulatorAmplitudeLastTime;
	std::array<uint32_t, kNumSources> sourceWaveIndexesLastTime;
	/// SynthMode::VIRTUAL_ANALOG: the controls the last block rendered with
	PairedSourceControls virtualAnalogLastTime;
	/// SynthMode::PHYSICAL: the exciters' and resonators' state
	PhysicalVoiceMemory physical_;
	/// SynthMode::KEOS: the Keos engine's per-voice state (its one note). Zero-initialised: keosNoteOn() re-arms it
	/// per note, but a voice that never took a note must not render on garbage
	keos::KeosVoice keos_{};

	int32_t filterGainLastTime;
	bool doneFirstRender;
	/// Set by noteOn: the initial patching ran before the envelopes were set up, so the first render must re-patch
	/// their destinations even if the envelope output hasn't changed since noteOn (e.g. an AHD sitting in its hold
	/// stage)
	bool envelopesNeedPatching{false};
	bool previouslyIgnoredNoteOff;
	bool sustainDeferredNoteOff{false}; // Key released while the pedal was down

	uint32_t orderSounded;

	int32_t overrideAmplitudeEnvelopeReleaseRate;

	bool justCreated{false};
	/// The sources changed in the render the voice sat out when created, still to be patched
	uint32_t sourcesMissed{0};

	/// Parameter locks of the note this voice is playing. Read by `patcher`.
	VoiceNoteLocks noteLocks;

	uint32_t getLocalLFOPhaseIncrement(LFO_ID lfoId, deluge::modulation::params::Local param);
	void setAsUnassigned(ModelStackWithSoundFlags* modelStack, bool deletingSong = false);
	bool render(ModelStackWithSoundFlags* modelStack, int32_t* soundBuffer, int32_t numSamples,
	            bool soundRenderingInStereo, bool applyingPanAtVoiceLevel, uint32_t sourcesChanged, bool doLPF,
	            bool doHPF, int32_t externalPitchAdjust, SharedPatching* shared);

	void calculatePhaseIncrements(ModelStackWithSoundFlags* modelStack);
	bool sampleZoneChanged(ModelStackWithSoundFlags* modelStack, int32_t s, MarkerType markerType);
	bool noteOn(ModelStackWithSoundFlags* modelStack, int32_t newNoteCodeBeforeArpeggiation,
	            int32_t newNoteCodeAfterArpeggiation, uint8_t velocity, uint32_t newSampleSyncLength, int32_t ticksLate,
	            uint32_t samplesLate, bool resetEnvelopes, int32_t fromMIDIChannel, const int16_t* mpeValues,
	            bool noteMightBeConstant = false);
	void noteOff(ModelStackWithSoundFlags* modelStack, bool allowReleaseStage = true);

	void randomizeOscPhases(const Sound& sound);
	void changeNoteCode(ModelStackWithSoundFlags* modelStack, int32_t newNoteCodeBeforeArpeggiation,
	                    int32_t newNoteCodeAfterArpeggiation, int32_t newInputMIDIChannel, const int16_t* newMPEValues);
	/// Whether a 12dB or 24dB ladder low-pass is so far open, with so little resonance, that its gain can stand in for
	/// it
	[[nodiscard]] bool lpfIsOpen() const;
	/// Whether the high-pass's cutoff is at its bottom, with no morph
	[[nodiscard]] bool hpfIsOpen() const;
	bool hasReleaseStage();
	void unassignStuff(bool deletingSong);
	[[nodiscard]] uint32_t getPriorityRating() const;
	void expressionEventImmediate(const Sound& sound, int32_t voiceLevelValue, int32_t s);
	void expressionEventSmooth(int32_t newValue, int32_t s);

	/// Release immediately with provided release rate
	/// Returns whether voice should still be left active
	bool doFastRelease(uint32_t releaseIncrement);

	/// Sets envelope to off (will interpolate through this render window).
	/// Returns whether voice should still be left active
	bool doImmediateRelease();

	/// Already fading at (or faster than) the soft-cull rate. Cull victim selection and the voice limit
	/// must treat such a voice as already gone, or it soaks up culls meant for live voices (issue #4721).
	/// Not a lowpass gate's tail: its envelope 1 is off (after a soft-cull-rate note-off, maybe) but it's still
	/// sounding, so it counts toward the limits and is the first to be stolen.
	[[nodiscard]] bool isCullFading() const {
		return envelopes[0].state >= EnvelopeStage::FAST_RELEASE
		       && envelopes[0].fastReleaseIncrement >= SOFT_CULL_INCREMENT && !filterSet.lpg().ringingOut();
	}

	bool speedUpRelease(uint32_t minFastReleaseIncrement = SOFT_CULL_INCREMENT);
	bool shouldBeDeleted() { return delete_this_voice_; }

	// This compares based on the priority of two voices
	[[nodiscard]] std::strong_ordering operator<=>(const Voice& other) const {
		return this->getPriorityRating() <=> other.getPriorityRating();
	}

private:
	// inline int32_t doFM(uint32_t *carrierPhase, uint32_t* lastShiftedPhase, uint32_t carrierPhaseIncrement, uint32_t
	// phaseShift);
	bool delete_this_voice_{false};

	void renderBasicSource(Sound& sound, ParamManagerForTimeline* paramManager, int32_t s, int32_t* oscBuffer,
	                       int32_t numSamples, bool stereoBuffer, int32_t sourceAmplitude,
	                       bool* unisonPartBecameInactive, int32_t overallPitchAdjust, bool doOscSync,
	                       uint32_t* oscSyncPos, uint32_t* oscSyncPhaseIncrements, int32_t amplitudeIncrement,
	                       uint32_t* getPhaseIncrements, bool getOutAfterPhaseIncrements, int32_t waveIndexIncrement);
	static bool adjustPitch(uint32_t& phaseIncrement, int32_t adjustment);

	/// SynthMode::VIRTUAL_ANALOG: render every unison part's two oscillators and two warpers into @p oscBuffer
	/// (interleaved stereo if @p stereoUnison) at the sources' amplitudes, ramped from @p amplitudes to
	/// @p amplitudesAtEnd across the block. They're added to what's in @p oscBuffer, or with @p overwrite (mono only)
	/// written over it, whatever it had. In voice_virtual_analog.cpp.
	///
	/// Not inlined into render() (and with it into Sound::render()): inlined, any change to this mode's code moved
	/// the instructions the other modes' voices run by a few either way. Out of line costs this mode about 15
	/// instructions a voice, and the other modes' code no longer changes with this one's
	[[gnu::noinline]] void renderVirtualAnalog(const Sound& sound, int32_t* oscBuffer, int32_t numSamples,
	                                           bool stereoUnison, bool overwrite, int32_t overallPitchAdjust,
	                                           const int32_t* amplitudes, const int32_t* amplitudesAtEnd,
	                                           const bool* modulatorsActive, bool firstRender);

	/// SynthMode::PHYSICAL: render every unison part's two exciters and resonators into @p oscBuffer, as
	/// renderVirtualAnalog() does its oscillators. In voice_physical.cpp
	[[gnu::noinline]] void renderPhysical(const Sound& sound, int32_t* oscBuffer, int32_t numSamples, bool stereoUnison,
	                                      bool overwrite, int32_t overallPitchAdjust, const int32_t* amplitudes,
	                                      const int32_t* amplitudesAtEnd);

	/// SynthMode::KEOS: render the Keos engine's voice into @p oscBuffer, as renderPhysical() does its exciters.
	/// @p stereo: the buffer is interleaved stereo (the engine's width side pair renders per channel) — the voice's
	/// keosWide gate in Voice::render decides it. In voice_keos.cpp
	[[gnu::noinline]] void renderKeos(const Sound& sound, int32_t* oscBuffer, int32_t numSamples, bool stereo,
	                                  bool overwrite, int32_t overallPitchAdjust, const int32_t* amplitudes,
	                                  const int32_t* amplitudesAtEnd);

	/// SynthMode::KEOS: re-arm the engine's voice for a new note — its envelopes, phases, filters and exciter start
	/// clean. In voice_keos.cpp
	[[gnu::noinline]] void keosNoteOn(int32_t note, uint8_t velocity);

	void renderSineWaveWithFeedback(int32_t* thisSample, int32_t numSamples, uint32_t* phase, int32_t amplitude,
	                                uint32_t phaseIncrement, int32_t feedbackAmount, int32_t* lastFeedbackValue,
	                                bool add, int32_t amplitudeIncrement);
	void renderFMWithFeedback(int32_t* thisSample, int32_t numSamples, int32_t* fmBuffer, uint32_t* phase,
	                          int32_t amplitude, uint32_t phaseIncrement, int32_t feedbackAmount,
	                          int32_t* lastFeedbackValue, int32_t amplitudeIncrement);
	void renderFMWithFeedbackAdd(int32_t* thisSample, int32_t numSamples, int32_t* fmBuffer, uint32_t* phase,
	                             int32_t amplitude, uint32_t phaseIncrement, int32_t feedbackAmount,
	                             int32_t* lastFeedbackValue, int32_t amplitudeIncrement);
	bool areAllUnisonPartsInactive(ModelStackWithSoundFlags& modelStack) const;
	void setupPorta(const Sound& sound);
	int32_t combineExpressionValues(const Sound& sound, int32_t expressionDimension) const;
};

/// What a physical @p sound's note asks of its PhysicalVoiceMemory at its start, from its unison part @p part once its
/// sources' activity and pitches are worked out: each source whose exciter is part of the note, or whose resonator the
/// routing feeds from elsewhere (physicalResonatorNeeded()), at its pitch, and its string. In voice_physical.cpp
PhysicalVoiceMemory::SourceRequests physicalSourceRequests(const Sound& sound, const VoiceUnisonPart& part);
