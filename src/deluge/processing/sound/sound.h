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
#include "model/clip/deferred_note_ons.h"
#include "model/mod_controllable/mod_controllable_audio.h"
#include "model/sample/sample_recorder.h"
#include "model/voice/paired_source_controls.h"
#include "model/voiced.h"
#include "modulation/arpeggiator.h"
#include "modulation/envelope_curve.h"
#include "modulation/knob.h"
#include "modulation/lfo.h"
#include "modulation/params/param.h"
#include "modulation/params/param_manager.h"
#include "modulation/params/param_set.h"
#include "modulation/patch/patcher.h"
#include "modulation/patch/polarity.h"
#include "modulation/sidechain/sidechain.h"
#include "processing/engines/audio_engine.h"
#include "processing/sound/effects_plan.h"
#include "processing/sound/sound_template.h"
#include "processing/source.h"
#include "util/misc.h"
#include <array>
#include <bitset>
#include <memory>
#include <optional>
#include <span>

struct CableGroup;
class StereoSample;
class Voice;
class Kit;
class ParamManagerForTimeline;
class TimelineCounter;
class Clip;
class GlobalEffectableForClip;
class ModelStackWithThreeMainThings;
class PatchingReservation;
class ModelStackWithSoundFlags;
class ModelStackWithModControllable;

#define PARAM_LPF_OFF (-1)

struct ParamLPF {
	int32_t p; // PARAM_LPF_OFF means none
	int32_t currentValue;
};

#define NUM_MOD_SOURCE_SELECTION_BUTTONS 2

/*
 * Sound can be either an Instrument or a Drum, in the form of SoundInstrument or SoundDrum respectively.
 * These classes are implemented using “multiple inheritance”, which is sacrilegious to many C++ programmers.
 * I (Rohan) consider it to be a more or less appropriate solution in this case and a few others in the Deluge codebase
 * where it’s used. It’s a little while though since I’ve sat and thought about what the alternatives could be and
 * whether anything else would be appropriate.
 *
 * Anyway, Sound (which may be named a bit too broadly) basically means a synth or sample, or any combination of the
 * two. And, to reiterate the above, it can exist as a “synth” as the melodic Output of one entire Clip(s), or as just a
 * Drum - one of the many items in a Kit, normally associated with a row of notes.
 */

/// The version a warble LFO saves with (warbleVersion). One read with less, or none, was saved before the warble got
/// stronger.
constexpr int32_t kWarbleVersion = 2;

/// The default volume every Sound gets from Sound::initParams(), as a user value (0-50).
constexpr int32_t kDefaultSoundVolumeUserValue = 40;
/// The depth of the VELOCITY -> LOCAL_VOLUME patch cable that Sound::setupAsSample() installs, as a user value.
constexpr int32_t kSampleDrumVelocityCableUserValue = 50;
constexpr int8_t kDefaultUnisonDetune = 8;

class Sound : public ModControllableAudio, public virtual Voiced {
public:
	using ActiveVoice = AudioEngine::VoicePool::pointer_type;

	Sound();
	~Sound() override {
		DeferredNoteOns::forgetSound(this);
		std::erase(AudioEngine::sounds, this);
		writeSynthMode(SynthMode::SUBTRACTIVE); // no longer counted as physical
	}
	// Not copied: a copy would be in its mode uncounted (physicalSoundCount())
	Sound(const Sound&) = delete;
	Sound& operator=(const Sound&) = delete;

	Patcher patcher;
	UnpatchedValues unpatchedVoiceValues; // Only looked at when a voice starts

	Source sources[kNumSources];

	// This is for the *global* params only, and begins with FIRST_GLOBAL_PARAM, so subtract that from your p value
	// before accessing this array!
	std::array<int32_t, deluge::modulation::params::kNumParams - deluge::modulation::params::FIRST_GLOBAL>
	    paramFinalValues{};
	std::array<int32_t, util::to_underlying(kFirstLocalSource)> globalSourceValues{};

	/// Sets one parameter lock on the voices started from a held pad's live (uncommitted) lock edits (those with
	/// that VoiceNoteLocks::liveEditTag) and re-patches them, so the edit is heard while the note sounds. UI context
	/// only.
	void updateLiveNoteLocks(uint16_t tag, int32_t param, int32_t value, ModelStackWithSoundFlags* modelStack);

	LFO globalLFO1;
	LFO globalLFO3;
	LFOConfig lfoConfig[LFO_COUNT];
	std::array<deluge::modulation::EnvelopeConfig, kNumEnvelopes> envelopeConfig{};

	bool invertReversed{}; // Used by the arpeggiator to invert the reverse flag just for the current voice

	// December 3, 2024
	// @todo
	// Commit 6534979986d465a0acf01018e066e1d7ca1d170e
	// From PR #2004 (LFO: cleanups in preparation for LFO2 sync support)
	// (https://github.com/SynthstromAudible/DelugeFirmware/pull/2004)
	// Removed four uint8_t lfo variables from this section and replaced them with the LFOConfig
	// definition above. This unknowingly introduced a "release" bug which changed the sound of the
	// Deluge synth engine compared to 1.1 as reported in issue #2660:
	// (https://github.com/SynthstromAudible/DelugeFirmware/issues/2660)
	// As a solution modKnobs is aligned to 8 bytes. I don't know why this fixes the problem but it seems to work even
	// with other changes to the class. We think the issue relates to the use of "offsetof" in the
	// param and patcher system (related to the paramFinalValues / globalSourceValues definitions above)

	alignas(8) ModKnob modKnobs[kNumModButtons][kNumPhysicalModKnobs];

	int32_t sideChainSendLevel = 0;

	uint8_t maxVoiceCount = 8;

	int16_t transpose = 0;
	int8_t cents = 0;
	PhaseIncrementFineTuner fineTuner;

	int8_t unisonDetune = kDefaultUnisonDetune;

	// For sending MIDI notes for SoundDrums
	uint8_t outputMidiChannel = MIDI_CHANNEL_NONE;
	uint8_t outputMidiNoteForDrum = MIDI_NOTE_NONE;

	int16_t modulatorTranspose[kNumModulators] = {0, -12};
	int8_t modulatorCents[kNumModulators] = {0, 0};

	PhaseIncrementFineTuner modulatorTransposers[kNumModulators];

	PhaseIncrementFineTuner unisonDetuners[kMaxNumVoicesUnison];
	int32_t unisonPan[kMaxNumVoicesUnison]{};
	// shouldDoPanning(unisonPan[u]) amplitudes, kept in sync by setupUnisonStereoSpread()
	int32_t unisonAmplitudeL[kMaxNumVoicesUnison] = {1073741823, 1073741823, 1073741823, 1073741823,
	                                                 1073741823, 1073741823, 1073741823, 1073741823};
	int32_t unisonAmplitudeR[kMaxNumVoicesUnison] = {1073741823, 1073741823, 1073741823, 1073741823,
	                                                 1073741823, 1073741823, 1073741823, 1073741823};
	static_assert(kMaxNumVoicesUnison == 8, "update the unison amplitude initialisers");

	bool modulator1ToModulator0 = false;
	/// SynthMode::VIRTUAL_ANALOG: what each modulator's warper does. SynthMode::PHYSICAL: each modulator's resonator
	std::array<AnalogWarpType, kNumModulators> analogWarpTypes{AnalogWarpType::FM, AnalogWarpType::FM};
	/// SynthMode::VIRTUAL_ANALOG and SynthMode::PHYSICAL: each modulator's pitch as a ratio of its target's, in
	/// hundredths (warpRatio()). A physical resonator's target is the note. 0 until it's set (older saves): then it's
	/// the modulator's transpose as a ratio
	std::array<int32_t, kNumModulators> analogWarpRatios{0, 0};
	/// SynthMode::VIRTUAL_ANALOG and PHYSICAL: how far each modulator is off its ratio, in cents, to ±kMaxWarpDetune
	std::array<int8_t, kNumModulators> analogWarpDetunes{0, 0};
	/// SynthMode::PHYSICAL: which exciters feed which resonators
	PhysicalRouting physicalRouting = PhysicalRouting::PAIRS;
	/// SynthMode::VIRTUAL_ANALOG and PHYSICAL: the paired-source controls shared by voices this block
	PairedSourceBlock pairedSourceBlock{};

	int32_t lastNoteCode = std::numeric_limits<int32_t>::min();

	VoicePriority voicePriority = VoicePriority::MEDIUM;

	std::array<uint32_t, kNumSources> oscRetriggerPhase{}; // 4294967295 means "off"
	std::array<uint32_t, kNumModulators> modulatorRetriggerPhase{};

	uint32_t timeStartedSkippingRenderingModFX{0};
	uint32_t timeStartedSkippingRenderingLFO{0};
	uint32_t timeStartedSkippingRenderingArp{0};

	virtual ArpeggiatorSettings* getArpSettings(InstrumentClip* clip = nullptr) = 0;
	virtual void setSkippingRendering(bool newSkipping);

	ModFXType getModFXType() override;
	bool setModFXType(ModFXType newType) final;
	[[nodiscard]] bool offersLowpassGate() const final { return true; } // its voices run it
	Sound* asSound() final { return this; }

	void patchedParamPresetValueChanged(uint8_t p, ModelStackWithSoundFlags* modelStack, int32_t oldValue,
	                                    int32_t newValue);
	void render(ModelStackWithThreeMainThings* modelStack, std::span<StereoSample> output, int32_t* reverbBuffer,
	            int32_t sideChainHitPending, int32_t reverbAmountAdjust = 134217728,
	            bool shouldLimitDelayFeedback = false, int32_t pitchAdjust = kMaxSampleValue,
	            SampleRecorder* recorder = nullptr);

	void ensureInaccessibleParamPresetValuesWithoutKnobsAreZero(Song* song) final; // Song may be NULL
	void ensureInaccessibleParamPresetValuesWithoutKnobsAreZero(ModelStackWithThreeMainThings* modelStack);
	void ensureInaccessibleParamPresetValuesWithoutKnobsAreZeroWithMinimalDetails(ParamManager* paramManager);
	void ensureParamPresetValueWithoutKnobIsZero(ModelStackWithAutoParam* modelStack);
	void ensureParamPresetValueWithoutKnobIsZeroWithMinimalDetails(ParamManager* paramManager, int32_t p);

	PatchCableAcceptance maySourcePatchToParam(PatchSource s, uint8_t p, ParamManager* paramManager);

	void resyncGlobalLFOs(bool reset_state = false);

	int8_t getKnobPos(uint8_t p, ParamManagerForTimeline* paramManager, uint32_t timePos, TimelineCounter* counter);
	int32_t getKnobPosBig(int32_t p, ParamManagerForTimeline* paramManager, uint32_t timePos, TimelineCounter* counter);
	bool learnKnob(MIDICable* cable, ParamDescriptor paramDescriptor, uint8_t whichKnob, uint8_t modKnobMode,
	               uint8_t midiChannel, Song* song) final;

	bool hasFilters();

	void sampleZoneChanged(MarkerType markerType, int32_t s, ModelStackWithSoundFlags* modelStack);
	void setNumUnison(int32_t newNum, ModelStackWithSoundFlags* modelStack);
	void setUnisonDetune(int32_t newAmount, ModelStackWithSoundFlags* modelStack);
	void setUnisonStereoSpread(int32_t newAmount);
	void setModulatorTranspose(int32_t m, int32_t value, ModelStackWithSoundFlags* modelStack);
	void setModulatorCents(int32_t m, int32_t value, ModelStackWithSoundFlags* modelStack);
	Error readFromFile(Deserializer& reader, ModelStackWithModControllable* modelStack, int32_t readAutomationUpToPos,
	                   ArpeggiatorSettings* arpSettings);
	void writeToFile(Serializer& writer, bool savingSong, ParamManager* paramManager, ArpeggiatorSettings* arpSettings,
	                 const char* pathAttribute = NULL);

	void voiceUnassigned(ModelStackWithSoundFlags* modelStack);
	/// Whether param p (a level, feedback or sustain) is ever above its minimum: its knob or automation, or a unipolar
	/// cable adding to it (which lifts it even with the knob at its minimum)
	bool paramEverAboveMinimum(int32_t p, ParamManager* paramManager) const;
	/// The same, but for a cable that would raise it
	[[gnu::always_inline]] bool valueEverAboveMinimum(int32_t p, ParamManager* paramManager) const {
		if (volumesOn != 0 && volumeBit(p) != 0) [[likely]] {
			return (volumesOn & volumeBit(p)) != 0;
		}
		return paramManager->getPatchedParamSet()->params[p].containsSomething(-2147483648);
	}

	static constexpr uint8_t kVolumeBits = 0b111;
	static constexpr uint8_t kVolumesKnown = 0b1000;
	static constexpr uint8_t volumeBit(int32_t p) {
		namespace params = deluge::modulation::params;
		return p == params::LOCAL_OSC_A_VOLUME   ? 1
		       : p == params::LOCAL_OSC_B_VOLUME ? 2
		       : p == params::LOCAL_NOISE_VOLUME ? 4
		                                         : 0;
	}

	/// As paramEverAboveMinimum(), but for the knob's current value
	bool paramCurrentlyAboveMinimum(int32_t p, ParamManagerForTimeline* paramManager);
	bool isSourceActiveCurrently(int32_t s, ParamManagerForTimeline* paramManager);
	bool isSourceActiveEverDisregardingMissingSample(int32_t s, ParamManager* paramManager);
	bool isSourceActiveEver(int32_t s, ParamManager* paramManager);
	bool isNoiseActiveEver(ParamManagerForTimeline* paramManager);
	void noteOn(ModelStackWithThreeMainThings* modelStack, ArpeggiatorBase* arpeggiator, int32_t noteCode,
	            int16_t const* mpeValues, uint32_t sampleSyncLength = 0, int32_t ticksLate = 0,
	            uint32_t samplesLate = 0, int32_t velocity = 64, int32_t fromMIDIChannel = 16,
	            bool noteMightBeConstant = false);
	void noteOff(ModelStackWithThreeMainThings* modelStack, ArpeggiatorBase* arpeggiator, int32_t noteCode);
	void allNotesOff(ModelStackWithThreeMainThings* modelStack, ArpeggiatorBase* arpeggiator);

	void noteOffPostArpeggiator(ModelStackWithSoundFlags* modelStack, int32_t noteCode = -32768);
	void noteOnPostArpeggiator(ModelStackWithSoundFlags* modelStack, int32_t newNoteCodeBeforeArpeggiation,
	                           int32_t newNoteCodeAfterArpeggiation, int32_t velocity, int16_t const* mpeValues,
	                           uint32_t sampleSyncLength, int32_t ticksLate, uint32_t samplesLate,
	                           int32_t fromMIDIChannel = 16, bool noteMightBeConstant = false);
	void polyphonicExpressionEventOnChannelOrNote(int32_t newValue, int32_t expressionDimension,
	                                              int32_t channelOrNoteNumber,
	                                              MIDICharacteristic whichCharacteristic) override;

	int16_t getMaxOscTranspose(InstrumentClip* clip);
	int16_t getMinOscTranspose();
	/// Sets the synth mode and what lives in the sound for it: oscillators, filters and mod knob functions. It changes
	/// no params or cables. Callers switching a sound a user is editing should use changeSynthMode(), which adds the
	/// cables the physical mode wants. You must update mod knob levels after calling this
	void setSynthMode(SynthMode value, Song* song);
	/// Switches the sound to `value` the way a user's edit does. It calls setSynthMode(), then, for a sound that wasn't
	/// in SynthMode::PHYSICAL and now is, setupPhysicalPatching() with `modelStack`, or for one that was and now isn't,
	/// puts back what that set. A null `modelStack` means this sound has no params here, as for a kit drum with no row
	/// in the clip: only the mode changes.
	/// Returns why the cables didn't go in, or NONE. The mode changes either way. You must update mod knob levels after
	/// calling this
	[[nodiscard]] Error changeSynthMode(SynthMode value, Song* song, ModelStackWithThreeMainThings* modelStack);
	[[nodiscard]] SynthMode getSynthMode() const { return synthMode; }
	/// Sets the sound up as `soundTemplate`, whatever it was before: envelope 1 and 2 modes, curves and params, the
	/// default expression cables (removed for MPE, where the envelopes do their job), and for SAMPLE the oscillators,
	/// filter, tuning and cables a new kit row has. Uses the param manager in `modelStack`. You must update mod knob
	/// levels after calling this
	// Returns whether it applied: without memory, or with Track Link room in every clip, for the cables it changes, it
	// changes nothing.
	bool applyTemplate(deluge::SoundTemplate soundTemplate, ModelStackWithThreeMainThings* modelStack);
	// Whether the template fits, reserving the patching it rebuilds, e.g. for every drum of a kit before any changes:
	// TOO_MANY_PATCH_CABLES without the cable slots its routes need, and INSUFFICIENT_RAM without the memory.
	Error templateFits(deluge::SoundTemplate soundTemplate, ModelStackWithThreeMainThings const* modelStack,
	                   PatchingReservation& reservation) const;
	/// What a sound gets on switching into SynthMode::PHYSICAL that lives in its params and cables rather than in the
	/// sound: velocity patched to each exciter's hardness, and to its brightness if it has one, the exciters' position
	/// off, and each resonator undamped (its modulator's pulse width at the bottom) at full level (its modulator's
	/// level at 50). setSynthMode() sets up the rest, and changeSynthMode() calls both. The cables all or none: none
	/// without the slots for them, in this clip or, with Track Link, in any clip sharing the sound, or without the
	/// memory to rebuild the patching. Returns why none went in (TOO_MANY_PATCH_CABLES, INSUFFICIENT_RAM), for the
	/// caller to show, or NONE
	[[nodiscard]] Error setupPhysicalPatching(ModelStackWithThreeMainThings* modelStack);

	virtual bool isDrum() { return false; }
	void setupAsSample(ParamManagerForTimeline* paramManager);
	/// The non-param part of what a new kit row gets, shared by setupAsSample() and the Sample template
	void setupSampleRowModes();
	void recalculateAllVoicePhaseIncrements(ModelStackWithSoundFlags* modelStack);
	void set_cents(int8_t new_cents);
	Error loadAllAudioFiles(bool mayActuallyReadFiles);
	/// `locks`: a voice's note locks, which take the place of the knob values of the params they lock
	bool envelopeHasSustainCurrently(int32_t e, ParamManagerForTimeline* paramManager,
	                                 const deluge::note_locks::LockSet* locks = nullptr);
	bool envelopeHasSustainEver(int32_t e, ParamManagerForTimeline* paramManager,
	                            const deluge::note_locks::LockSet* locks = nullptr);
	bool renderingOscillatorSyncCurrently(ParamManagerForTimeline* paramManager);
	bool renderingOscillatorSyncEver(ParamManager* paramManager);
	void setupAsBlankSynth(ParamManager* paramManager, bool is_dx = false);
	/// The init patch: a plain saw (oscillator 2 off), the ladder filter fully open, and the ADSR template for the
	/// rest. For new synths
	void setupAsNewSynth(ParamManager* paramManager);
	void modButtonAction(uint8_t whichModButton, bool on, ParamManagerForTimeline* paramManager) final;
	bool modEncoderButtonAction(uint8_t whichModEncoder, bool on, ModelStackWithThreeMainThings* modelStack) final;
	static void writeParamsToFile(Serializer& writer, ParamManager* paramManager, bool writeAutomation);
	// Returns whether the parameters included the arpeggiator rate, which old songs convert.
	static bool readParamsFromFile(Deserializer& reader, ParamManagerForTimeline* paramManager,
	                               int32_t readAutomationUpToPos);
	static bool readParamTagFromFile(Deserializer& reader, char const* tagName, ParamManagerForTimeline* paramManager,
	                                 int32_t readAutomationUpToPos);
	static void initParams(ParamManager* paramManager);
	static Error createParamManagerForLoading(ParamManagerForTimeline* paramManager);
	int32_t hasAnyTimeStretchSyncing(ParamManagerForTimeline* paramManager, bool getSampleLength = false,
	                                 int32_t note = 0);
	int32_t hasCutOrLoopModeSamples(ParamManagerForTimeline* paramManager, int32_t note, bool* anyLooping = nullptr);
	bool hasCutModeSamples(ParamManagerForTimeline* paramManager);
	bool allowsVeryLateNoteStart(InstrumentClip* clip, ParamManagerForTimeline* paramManager);
	void fastReleaseAllVoices(ModelStackWithSoundFlags* modelStack);
	void recalculatePatchingToParam(uint8_t p, ParamManagerForTimeline* paramManager);
	void doneReadingFromFile();
	virtual void setupPatchingForAllParamManagers(Song* song) {}
	/// Sets modulator @p modulator's warp type, then sets the patching up again for @p song: which of its controls a
	/// cable acts on depends on the type (maySourcePatchToParam())
	void setAnalogWarpType(int32_t modulator, AnalogWarpType type, Song* song);
	void compensateVolumeForResonance(ModelStackWithThreeMainThings* modelStack);
	// void channelAftertouchReceivedFromInputMIDIChannel(int32_t newValue);
	ModelStackWithAutoParam* getParamFromModEncoder(int32_t whichModEncoder, ModelStackWithThreeMainThings* modelStack,
	                                                bool allowCreation = true) final;
	void reassessRenderSkippingStatus(ModelStackWithSoundFlags* modelStack, bool shouldJustCutModFX = false);
	void getThingWithMostReverb(Sound** soundWithMostReverb, ParamManager** paramManagerWithMostReverb,
	                            GlobalEffectableForClip** globalEffectableWithMostReverb,
	                            int32_t* highestReverbAmountFound, ParamManagerForTimeline* paramManager);
	virtual bool readTagFromFile(Deserializer& reader, char const* tagName) = 0;
	void detachSourcesFromAudioFiles();

	// Yup, inlining this helped a tiny bit.
	[[gnu::always_inline]] int32_t getSmoothedPatchedParamValue(int32_t p, ParamManager& paramManager) const {
		if (paramLPF.p == p) {
			return paramLPF.currentValue;
		}
		return paramManager.getPatchedValueForRender(p);
	}
	[[nodiscard]] [[gnu::always_inline]] int32_t getSmoothedPatchedParamValue(int32_t p,
	                                                                          const ParamRenderValues& values) const {
		if (paramLPF.p == p) {
			return paramLPF.currentValue;
		}
		return values.get(p);
	}

	void notifyValueChangeViaLPF(int32_t p, bool shouldDoParamLPF, ModelStackWithThreeMainThings const* modelStack,
	                             int32_t oldValue, int32_t newValue, bool fromAutomation);
	void deleteMultiRange(int32_t s, int32_t r);
	void wontBeRenderedForAWhile() override;
	virtual ArpeggiatorBase* getArp() = 0;
	void possiblySetupDefaultExpressionPatching(ParamManager* paramManager);

	/// KEOS's fast peak limiter (run in render(), after the voices sum and before the FX): one gain per channel,
	/// Q30 with 1<<30 = unity. The exciter and — above all — summing a chord push the synth past full scale, and
	/// that hard clip is the harshness; the limiter pulls the gain down fast when a peak would pass the ceiling and
	/// lets it recover slowly. Only runs in KEOS mode, so no other mode pays for it or changes.
	int32_t keosLimiterGainL = 1 << 30;
	int32_t keosLimiterGainR = 1 << 30;

	/// KEOS's per-sound chorus (run in render(), before the limiter): the summed voices go into a short delay line
	/// per channel and are read back at a slowly modulated delay (10 ms base, ±0.5 ms, 0.45 Hz, the channels' LFOs
	/// a quarter turn apart), then crossfaded with the dry at the Chorus knob's wet fraction. One ring per channel,
	/// 512 deep each (the longest read is 463): a single interleaved ring would make L read R's history. Knob 0
	/// bypasses the whole thing; the ring is zeroed on the edges so a stale tail can't leak into a later use.
	/// Only runs in KEOS mode, so no other mode pays for it or changes.
	std::array<int32_t, 512> keosChorusBufL{};
	std::array<int32_t, 512> keosChorusBufR{};
	int32_t keosChorusWr = 0;     ///< the ring's next-write index, into both rings at once
	float keosChorusPhase = 0.0f; ///< the LFO's phase in turns, kept in [0, 1)
	bool keosChorusWasOff = true; ///< whether the rings' contents are untrusted (zeroed at the last off edge / skip)

	/// KEOS's stereo delay (run in render(), after the limiter): a Haas spread — one channel is delayed by up to
	/// 5 ms (220 samples), which pulls the image toward the undelayed side. One 512-entry ring holds the delayed
	/// channel's dry history (512 = 11.6 ms, past the 220-sample knob max, and a power of two for the mask). The
	/// knob (GLOBAL_KEOS_DELAY, bipolar) picks the side: negative delays L, positive R, 0 bypasses. On the engage
	/// edge the ring is zeroed and the channel crossfades dry→delayed over 5 ms (keosDelayFade, Q30), so grabbing
	/// the knob mid-note can't click. Only runs in KEOS mode, so no other mode pays for it or changes.
	std::array<int32_t, 512> keosDelayBuf{};
	int32_t keosDelayWr = 0;         ///< the ring's next-write index
	int32_t keosDelayFade = 1 << 30; ///< the dry→delayed crossfade, Q30; 0 at the engage edge, ramped over 220 samples
	bool keosDelayWasOff = true;     ///< whether the knob was at centre on the last render (spots the engage edge)

	int32_t getShiftAmountForSaturation() const { return (clippingAmount >= 2) ? (clippingAmount - 2) : 0; }

	///	clipping amount must be greater than 0! Check before calling
	/// Shift amount is givben by getShiftAmountForSaturation
	[[gnu::always_inline]] void saturate(int32_t* data, uint32_t* workingValue, int32_t shiftAmount) {
		// Clipping
		//*data = getTanHUnknown(*data, 5 + clippingAmount) << (shiftAmount);
		*data = getTanHAntialiased(*data, workingValue, 5 + clippingAmount) << (shiftAmount);
	}
	uint32_t getSyncedLFOPhaseIncrement(const LFOConfig& config);
	/// getSyncedLFOPhaseIncrement() at another tempo than the one playing
	/// @param tickInverse the tempo, as Song::divideByTimePerTimerTick
	static uint32_t syncedLFOPhaseIncrement(const LFOConfig& config, uint32_t tickInverse);

	/// @brief Does this sound have any active voices?
	[[nodiscard]] bool hasActiveVoices() const override { return !voices_.empty(); }

	/// @brief Get the number of active voices
	[[nodiscard]] size_t numActiveVoices() const { return voices_.size(); }

	/// @brief Immediately ends all active voices
	void killAllVoices() override;

	/// @brief Get the voice with the lowest priority
	/// @return The voice with the lowest priority
	[[nodiscard]] const ActiveVoice& getLowestPriorityVoice() const;

	/// @brief Get the voices for this sound
	[[nodiscard]] const deluge::fast_vector<ActiveVoice>& voices() const { return voices_; }

	/// @brief Releases a given voice from the Sound
	/// @param voice The voice to release
	/// @param modelStack The model stack to use for the release
	/// @param erase Whether to erase the voice from the list of active voices (default: true)
	void freeActiveVoice(const ActiveVoice& voice, ModelStackWithSoundFlags* modelStack = nullptr, bool erase = true);

	// Voiced overrides
	bool anyNoteIsOn() override;
	bool allowNoteTails(ModelStackWithSoundFlags* modelStack, bool disregardSampleLoop = false) override;
	void prepareForHibernation() override;
	/// Start (or queue, see DeferredNoteOns) the voices for the note-ons an arpeggiator returned
	void startArpNoteOns(ModelStackWithSoundFlags* modelStack, ArpReturnInstruction const& instruction);

	virtual const char* getName() { return nullptr; }

	/// How much to scale the depths of each LFO's cables by: 1.0 for an LFO not in legacyConversions
	/// @param rateKnobs each LFO's rate param, by LFO_ID
	std::array<double, LFO_COUNT> legacyWarbleScales(std::span<const int32_t, LFO_COUNT> rateKnobs,
	                                                 uint32_t tickInverse) const;
	/// Scales the depths of the old warbles' cables too
	void convertLegacyParams(ParamManager& paramManager, uint32_t tickInverse, int32_t effectiveLength) final;
	void convertLegacyPresets(uint32_t tickInverse) final;

private:
	/// A cable to modulator @p modulator's control @p control: only to what the modulator does, and waiting for its
	/// level (and feedback, for its feedback) where they make it do nothing at their bottom
	PatchCableAcceptance modulatorCableAcceptance(int32_t modulator, WarperControl control, ParamManager* paramManager);
	uint32_t getGlobalLFOPhaseIncrement(LFO_ID lfoId, deluge::modulation::params::Global param);
	void recalculateFineTuner();
	void recalculateModulatorTransposer(uint8_t m, ModelStackWithSoundFlags* modelStack);
	void setupUnisonDetuners(ModelStackWithSoundFlags* modelStack);
	void setupUnisonStereoSpread();
	void calculateEffectiveVolume();
	void ensureKnobReferencesCorrectVolume(Knob& knob);
	Error readTagFromFileOrError(Deserializer& reader, char const* tagName, ParamManagerForTimeline* paramManager,
	                             int32_t readAutomationUpToPos, ArpeggiatorSettings* arpSettings, Song* song);

	/// Sets or clears the LFO's bit of legacyConversions, from its type and the warbleVersion read for it
	void markLegacyWarble(LFO_ID lfoId, int32_t warbleVersion);
	/// The warbleVersion attribute, if the LFO is a warble
	void writeWarbleVersion(Serializer& writer, LFO_ID lfoId);
	void writeSourceToFile(Serializer& writer, int32_t s, char const* tagName);
	Error readSourceFromFile(Deserializer& reader, int32_t s, ParamManagerForTimeline* paramManager,
	                         int32_t readAutomationUpToPos);
	void stopSkippingRendering(ArpeggiatorSettings* arpSettings);
	void startSkippingRendering(ModelStackWithSoundFlags* modelStack);
	void getArpBackInTimeAfterSkippingRendering(ArpeggiatorSettings* arpSettings);
	void doParamLPF(int32_t numSamples, ModelStackWithSoundFlags* modelStack);
	void stopParamLPF(ModelStackWithSoundFlags* modelStack);

	bool renderingVoicesInStereo(ModelStackWithSoundFlags* modelStack);
	void setupDefaultExpressionPatching(ParamManager* paramManager);
	/// A cable from @p source to @p p at @p userAmount (0 to 50), unless there's one already. False if there wasn't
	/// the slot for it. Changes polarity for all clips if polarity is passed and they're linked.
	bool addCableIfMissing(ModelStackWithThreeMainThings* modelStack, PatchSource source, int32_t p, int32_t userAmount,
	                       std::optional<Polarity> polarity = std::nullopt);
	void pushSwitchActionOnEncoderForParam(int32_t p, bool on, ModelStackWithThreeMainThings* modelStack);
	ModelStackWithAutoParam* getParamFromModEncoderDeeper(int32_t whichModEncoder,
	                                                      ModelStackWithThreeMainThings* modelStack,
	                                                      bool allowCreation = true);

public:
	// What every render reads of the sound itself, kept together (with voices_) as each cache line of it can be a wait
	// for memory. What effects are on is in ModControllableAudio
	ParamLPF paramLPF{};
	uint32_t sourcesChanged{}; // Applies from first source up to FIRST_UNCHANGEABLE_SOURCE
	int32_t volumeNeutralValueForUnison{0};
	uint32_t startSkippingRenderingAtTime = 0; // Valid when not 0. Allows a wait-time before render skipping starts,
	                                           // for if mod fx are on
	std::bitset<kNumExpressionDimensions> expressionSourcesChangedAtSynthLevel{0};
	// I really didn't want to store these here, since they're stored in the ParamManager, but.... complications! Always
	// 0 for Drums - that was part of the problem - a Drum's main ParamManager's expression data has been sent to the
	// "polyphonic" bit, and we don't want it to get referred to twice. These get manually refreshed in setActiveClip().
	std::array<int32_t, kNumExpressionDimensions> monophonicExpressionValues{};
	/// Written only through writeSynthMode() (by setSynthMode() and reading), which counts the physical ones
	SynthMode synthMode = SynthMode::SUBTRACTIVE;
	bool oscillatorSync = false;
	PolyphonyMode polyphonic = PolyphonyMode::POLY;
	uint8_t numUnison = 1;
	uint8_t unisonStereoSpread = 0;
	bool skippingRendering = true;
	/// Set when a voice starts with parameter locks; render() clears it once no voice has any. Lets render() skip
	/// looking at voices' locks entirely in the usual case.
	bool voicesMayHaveNoteLocks{false};
	/// The effects the last render had on. One that isn't on now is put away once, rather than every render, and
	/// needn't be looked at. The compressor's threshold can come from a file, so to begin with that has to be too
	EffectStages effectsLastTime = [] {
		EffectStages stages;
		stages.set(EffectStage::COMPRESSOR);
		return stages;
	}();
	/// Which of the oscillators' and the noise's volumes are above their minimum (volumeBit()), with kVolumesKnown.
	/// Only while render() has its voices render, as each of them asks several times, and only if none is automated:
	/// 0 otherwise
	uint8_t volumesOn = 0;
	/// How this render's voices saturate, worked out once a render by render() (with saturationRamp, for SMOOTH)
	enum class VoiceSaturation : uint8_t { OFF, LEGACY, SMOOTH };
	VoiceSaturation voiceSaturation = VoiceSaturation::OFF;
	// Transient CC64 controller state; intentionally not an automatable parameter.
	bool sustainPedalDown{false};

private:
	/// @brief the list of active voices for this sound
	// O(n) lookup is fine when most of the time we're iterating over all voices anyways.
	// Went with a vector instead of a list so that we don't need to always allocate if
	// we're constantly cycling between a minimum and maximum number of voices.
	deluge::fast_vector<ActiveVoice> voices_;

	/// @brief Acquire a voice for use by a note
	/// Internally this will either acquire a new voice or steal an existing one
	/// @return The acquired voice
	const ActiveVoice& acquireVoice() noexcept(false); // throws an exception if no memory is available

	/// @brief Check if a voice exists in the list of active voices
	void checkVoiceExists(const ActiveVoice& voice, const char* error) const;

	/// @brief Steals a currently-in-use voice for use by another note
	/// @return The stolen voice
	const ActiveVoice& stealOneActiveVoice();

	/// @brief Force a voice to release very quickly - will be almost instant but click-free
	void terminateOneActiveVoice();

	/// @brief Force a voice to release, or speed up its release if it's already releasing
	void forceReleaseOneActiveVoice();

	/// Every write of synthMode goes through here, keeping physicalSoundCount() exact
	void writeSynthMode(SynthMode value);
	/// How many Sounds are in SynthMode::PHYSICAL
	static inline int32_t numPhysical_ = 0;
	friend int32_t physicalSoundCount();
};

/// How many Sounds exist in SynthMode::PHYSICAL: while any does, the physical engine keeps spare memory ready
/// (maintainPhysicalPools()). Main-loop context only.
inline int32_t physicalSoundCount() {
	return Sound::numPhysical_;
}
