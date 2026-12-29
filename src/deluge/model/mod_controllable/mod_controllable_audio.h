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

#pragma once
#include "modulation/params/patch_cable_preset_values.h"

#include "definitions_cxx.hpp"
#include "deluge/dsp/granular/GranularProcessor.h"
#include "deluge/dsp/trio/trio_fx.h"
#include "dsp/compressor/rms_feedback.h"
#include "dsp/delay/delay.h"
#include "dsp/smooth_distortion.h"
#include "dsp/stereo_sample.h"
#include "hid/button.h"
#include "model/fx/stutterer.h"
#include "model/mod_controllable/ModFXProcessor.h"
#include "model/mod_controllable/filters/filter_config.h"
#include "model/mod_controllable/mod_controllable.h"
#include "modulation/knob.h"
#include "modulation/lfo.h"
#include "modulation/midi/midi_knob_array.h"
#include "modulation/params/param_descriptor.h"
#include "modulation/params/param_set.h"
#include "modulation/sidechain/sidechain.h"
#include <bitset>
#include <optional>

class Clip;
class Knob;
class MIDICable;
class ModelStack;
class ModelStackWithTimelineCounter;
class ParamManager;
class Serializer;
class Serializer;
class Deserializer;
class Sound;

/// Which saturation, bitcrush and decimation a sound, kit, audio clip or song runs
enum class DistortionMode : uint8_t {
	/// The original ones: saturation in 15 steps (clippingAmount), bitcrush in 8, decimation interpolating
	LEGACY,
	/// dsp/smooth_distortion.h: all three continuous, saturation a param (UNPATCHED_SATURATION)
	SMOOTH,
};

/// The version a warble or dimension mod FX saves with (modFXVersion). One read with less, or none, was saved while
/// they played louder than the other types.
constexpr int32_t kModFXVersion = 2;

class ModControllableAudio : public ModControllable {
public:
	// What every render of a sound reads, kept together as each cache line of it can be a wait for memory
	FilterMode lpfMode;
	FilterMode hpfMode;
	FilterRoute filterRoute;
	int32_t postReverbVolumeLastTime{};
	/// SMOOTH for anything new. A file from before there was a choice loads as LEGACY if it uses any of the three, so
	/// it sounds as it did (resolveLoadedDistortionMode())
	DistortionMode distortionMode = DistortionMode::SMOOTH;
	ModFXType modFXType_;
	/// Stereo width of the output, from -dsp::kMaxStereoWidth (mono) through 0 (unchanged) to dsp::kMaxStereoWidth
	/// (side doubled). See dsp/stereo_width.h.
	int8_t stereoWidth{0};
	uint8_t clippingAmount; // The legacy saturation, 0 to 15. Song probably doesn't currently use this?
	bool sampleRateReductionOnLastTime;

	ModControllableAudio();
	virtual ~ModControllableAudio();
	virtual void cloneFrom(ModControllableAudio* other);
	// Copies the other's baselines, and whether they may be late.
	void clonePresetsFrom(ModControllableAudio const& other);
	bool bindPresetValues(ParamManager* manager) override;
	bool isBoundToPresetValues(ParamManager* manager) override;
	// Binds a manager's collections to no baseline, keeping each clip value.
	static void detachPresetValues(ParamManager* manager);
	// Scales the baselines of the cables from source, an old warble LFO, moving those of the knobs its unipolar cables
	// go to, as PatchCableSet::scaleWarbleDepths() does a clip's. Clips bound to the baselines move with them.
	void scalePresetWarbleDepths(PatchSource source, double scale);
	[[nodiscard]] bool presetValuesMayBeLate() const override { return presets_late_; }
	// Whether a baseline address is one of this owner's, which it frees as it's deleted.
	[[nodiscard]] bool holdsPreset(const int32_t* preset) const;
	void presetValuesEstablished() override { presets_late_ = false; }
	[[nodiscard]] bool isQuantizedStuttering() const override { return stutterer.isQuantizedStutter(this); }
	int32_t* reuseZeroPresetPatchCable(Song* song, uint32_t id);
	// A preset saved the route with this polarity, which a reset recreating it gives it.
	void notePresetPatchCablePolarity(uint32_t id, Polarity polarity);
	// Undo gives the route's baseline back the polarity it had, or none known.
	void restorePresetPatchCablePolarity(uint32_t id, std::optional<Polarity> polarity);
	int32_t* getPresetValueStorage(deluge::modulation::params::Kind kind, int32_t id) override;
	[[nodiscard]] bool hasPresetValueStorage(deluge::modulation::params::Kind kind, int32_t id) const override;
	[[nodiscard]] const PatchCablePresetValues& getPresetPatchCableValues() const;
	[[nodiscard]] int32_t getPresetValue(deluge::modulation::params::Kind kind, int32_t id) const;

private:
	// The preset baselines. Only read when a value changes outside playback, so they are kept
	// in SDRAM, out of the object, allocated when first needed and never moved while it lives.
	struct PresetValues {
		PatchCablePresetValues patchCables;
		std::array<int32_t, deluge::modulation::params::kNumParams> patched{};
		std::array<int32_t, deluge::modulation::params::kMaxNumUnpatchedParams> unpatched{};
		// Which fixed baselines are known: read from a song, or captured from the first clip bound to them.
		std::bitset<deluge::modulation::params::kNumParams> patchedKnown;
		std::bitset<deluge::modulation::params::kMaxNumUnpatchedParams> unpatchedKnown;
		std::array<int32_t, deluge::modulation::params::SEQUENCER_KIT_NUM_PARAMS> sequencer{};
		std::bitset<deluge::modulation::params::SEQUENCER_KIT_NUM_PARAMS> sequencerKnown;
		bool hasPatchCables = false;
	};
	PresetValues* presets_ = nullptr;
	bool presets_late_ = false;
	PresetValues* ensurePresets();
	// Reads a song's route baselines into presets, or, without them, past them.
	static void readPresetPatchCables(Deserializer& reader, PresetValues* presets);
	void freePresets();
	static void writeLayeredParamTags(Serializer& writer, ParamManager* paramManager);
	static bool readLayeredParamTag(Deserializer& reader, char const* tagName, ParamManagerForTimeline* paramManager,
	                                int32_t readAutomationUpToPos);

public:
	void processStutter(std::span<StereoSample> buffer, ParamManager* paramManager);
	void processReverbSendAndVolume(std::span<StereoSample> buffer, int32_t* reverbBuffer, int32_t postFXVolume,
	                                int32_t postReverbVolume, int32_t reverbSendAmount, int32_t pan = 0,
	                                bool doAmplitudeIncrement = false);
	void writeAttributesToFile(Serializer& writer);
	void writeTagsToFile(Serializer& writer, bool savingSong = true);
	virtual Error readTagFromFile(Deserializer& reader, char const* tagName, ParamManagerForTimeline* paramManager,
	                              int32_t readAutomationUpToPos, ArpeggiatorSettings* arpSettings, Song* song);
	// Reads the baselines a song saves for the output: RESULT_TAG_UNUSED for another tag, and INSUFFICIENT_RAM
	// without memory to hold them, as loading without them would lose them.
	Error readPresetValuesTag(Deserializer& reader, char const* tagName);
	// A song's baselines for the output, which readPresetValuesTag() reads back.
	void writePresetValuesToFile(Serializer& writer) const;
	/// @param unit The q31 level normal signals peak at here, for the smooth bitcrush's floor (kSoundUnit for a sound,
	/// kClipUnit for a kit, audio clip or the song)
	void processSRRAndBitcrushing(std::span<StereoSample> buffer, int32_t* postFXVolume, ParamManager* paramManager,
	                              float unit);
	/// The same on one channel, giving what it would give two equal ones, if decimationIsMono()
	void processSRRAndBitcrushing(std::span<q31_t> buffer, int32_t* postFXVolume, ParamManager* paramManager,
	                              float unit);
	static void writeParamAttributesToFile(Serializer& writer, ParamManager* paramManager, bool writeAutomation,
	                                       int32_t* valuesForOverride = nullptr);
	static void writeParamTagsToFile(Serializer& writer, ParamManager* paramManager, bool writeAutomation,
	                                 int32_t* valuesForOverride = nullptr);
	static bool readParamTagFromFile(Deserializer& reader, char const* tagName, ParamManagerForTimeline* paramManager,
	                                 int32_t readAutomationUpToPos);
	static void initParams(ParamManager* paramManager);
	virtual void wontBeRenderedForAWhile();
	void beginStutter(ParamManagerForTimeline* paramManager);
	void endStutter(ParamManagerForTimeline* paramManager);
	virtual ModFXType getModFXType() = 0;
	virtual bool setModFXType(ModFXType newType);
	bool offerReceivedCCToLearnedParamsForClip(MIDICable& cable, uint8_t channel, uint8_t ccNumber, uint8_t value,
	                                           ModelStackWithTimelineCounter* modelStack, int32_t noteRowIndex = -1);
	bool offerReceivedCCToLearnedParamsForSong(MIDICable& cable, uint8_t channel, uint8_t ccNumber, uint8_t value,
	                                           ModelStackWithThreeMainThings* modelStackWithThreeMainThings);
	bool offerReceivedPitchBendToLearnedParams(MIDICable& cable, uint8_t channel, uint8_t data1, uint8_t data2,
	                                           ModelStackWithTimelineCounter* modelStack, int32_t noteRowIndex = -1);
	/// Learna knob to a particular parameter.
	///
	/// @param cable The source MIDI cable, or null if learning a mod knob
	virtual bool learnKnob(MIDICable* cable, ParamDescriptor paramDescriptor, uint8_t whichKnob, uint8_t modKnobMode,
	                       uint8_t midiChannel, Song* song);
	bool unlearnKnobs(ParamDescriptor paramDescriptor, Song* song);
	virtual void ensureInaccessibleParamPresetValuesWithoutKnobsAreZero(Song* song) {} // Song may be NULL
	/// Whether the LPF slot offers the lowpass gate (FilterMode::LPG), which only a voice can run: its level is the
	/// voice's VCA. So a Sound (a synth or a kit row) does, and the filters of kits, audio clips and the song don't
	[[nodiscard]] virtual bool offersLowpassGate() const { return false; }
	/// This as a Sound, or null if it isn't one
	virtual Sound* asSound() { return nullptr; }
	ModelStackWithAutoParam* getParamFromMIDIKnob(MIDIKnob& knob, ModelStackWithThreeMainThings* modelStack) override;

	// EQ
	int32_t bassFreq{}; // These two should eventually not be variables like this
	int32_t trebleFreq{};

	int32_t withoutTrebleL;
	int32_t bassOnlyL;
	int32_t withoutTrebleR;
	int32_t bassOnlyR;

	// Delay
	Delay delay;
	StutterConfig stutterConfig;

	/// Whether distortionMode was read from the file, so resolveLoadedDistortionMode() leaves it as it is
	bool distortionModeInFile = false;
	[[nodiscard]] bool smoothDistortion() const { return distortionMode == DistortionMode::SMOOTH; }
	/// After reading a file, once for each ParamManager that goes with this: if the file didn't say which mode and
	/// any of saturation, bitcrush or decimation is in use (on, automated or MIDI learned), LEGACY
	void resolveLoadedDistortionMode(ParamManager* paramManager);
	/// What of this was read from an old file and isn't converted yet (Song::convertLegacyParams()): bit 1 << LFO_ID
	/// for a warble LFO, or kLegacyModFXLevel
	uint8_t legacyConversions{0};
	/// A mod FX from before kModFXVersion, whose level the volume has to make up for
	static constexpr uint8_t kLegacyModFXLevel = 1 << LFO_COUNT;
	/// Converts what legacyConversions says in one ParamManager, which must not be bound to the preset baselines, as
	/// those convert too. Leaves legacyConversions set, for this one's other ParamManagers
	/// @param tickInverse the song's tempo, as Song::divideByTimePerTimerTick
	/// @param effectiveLength the loop length the automation wraps at
	virtual void convertLegacyParams(ParamManager& paramManager, uint32_t tickInverse, int32_t effectiveLength);
	/// convertLegacyParams() for the preset baselines. Call once, with no ParamManager bound to them
	virtual void convertLegacyPresets(uint32_t tickInverse);
	/// The unpatched param which turns the mod FX off while it's at its minimum, if one does
	[[nodiscard]] virtual std::optional<int32_t> modFXOffParam() const { return std::nullopt; }
	/// Whether any of the legacy saturation, bitcrush or decimation is in use here, with this ParamManager (or none)
	bool usesLegacyDistortion(ParamManager* paramManager);
	/// The smooth saturation's drive as it ramps from one render to the next. A Sound's voices share their Sound's
	deluge::dsp::smooth::saturation::Ramp saturationRamp;

	/// The q31 levels normal signals peak at, for a sound and for a kit, audio clip or the song: where the smooth
	/// saturation's knee and the smooth bitcrush's floor are based on expected level. Measured in delugemu off default
	/// shift+synth
	static constexpr float kSoundUnit = 4194304.f; // 2^22
	static constexpr float kClipUnit = 33554432.f; // 2^25

	// Mod FX
	ModFXProcessor modfx{};
	RMSFeedbackCompressor compressor;
	GranularProcessor* grainFX{nullptr};
	TrioFX* trioFX{nullptr}; ///< Allocated while the mod FX is the trio.

	uint32_t lowSampleRatePos{};
	uint32_t highSampleRatePos{};
	StereoSample lastSample;
	StereoSample grabbedSample;
	StereoSample lastGrabbedSample;

	SideChain sidechain; // Song doesn't use this, despite extending this class

	deluge::fast_vector<MIDIKnob> midi_knobs;

	static bool isBitcrushingEnabled(int32_t value) { return value >= -2113929216; }
	static bool isSRREnabled(int32_t value) { return value != INT32_MIN; }

protected:
	/// Reads a mod FX type, and notes in legacyConversions whether it's one whose level has changed. A modFXVersion,
	/// which a file has after the type, then says if it was saved since
	ModFXType readModFXType(Deserializer& reader);
	/// Mod FX, EQ then delay, each if it's on
	void processFX(std::span<StereoSample> buffer, ModFXType modFXType, int32_t modFXRate, int32_t modFXDepth,
	               const Delay::State& delayWorkingState, int32_t* postFXVolume, ParamManager* paramManager,
	               bool anySoundComingIn, q31_t reverbSendAmount);
	void processModFX(std::span<StereoSample> buffer, ModFXType modFXType, int32_t modFXRate, int32_t modFXDepth,
	                  int32_t* postFXVolume, ParamManager* paramManager, bool anySoundComingIn, q31_t reverbSendAmount);
	/// @param bass, treble The EQ's levels (UNPATCHED_BASS and UNPATCHED_TREBLE), which are off at 0
	void processEQ(std::span<StereoSample> buffer, ParamManager* paramManager, int32_t bass, int32_t treble);
	/// The same on one channel, giving what it would give two equal ones, if eqIsMono()
	void processEQ(std::span<q31_t> buffer, ParamManager* paramManager, int32_t bass, int32_t treble);
	/// Whether the state left from earlier renders is the same in both channels, for one that hasn't been stereo to
	/// carry on as mono. For bitcrush and decimation, at this decimation (UNPATCHED_SAMPLE_RATE_REDUCTION)
	[[nodiscard]] bool decimationIsMono(int32_t sampleRateReduction) const;
	/// For the EQ, near enough: closer than its filters can tell apart
	[[nodiscard]] bool eqIsMono(int32_t bass, int32_t treble) const;
	void switchDelayPingPong();
	void switchDelayAnalog();
	void switchDelaySyncType();
	void switchDelaySyncLevel();
	void switchLPFMode();
	void switchHPFMode();
	void clearModFXMemory();
	/// how long the mod FX and compressor keep going once their input is silent
	[[nodiscard]] int32_t getSamplesUntilFXTailsEnd(ModFXType modFXType) const;

	/// What kind of unpatched parameters this ModControllable uses.
	///
	/// This should be UNPATCHED_GLOBAL for GlobalEffectable and UNPATCHED_SOUND for Sound. If a new ModControllable
	/// subclass is
	deluge::modulation::params::Kind unpatchedParamKind_;

	char const* getFilterTypeDisplayName(FilterType currentFilterType);
	char const* getFilterModeDisplayName(FilterType currentFilterType);
	char const* getLPFModeDisplayName();
	char const* getHPFModeDisplayName();
	char const* getDelayTypeDisplayName();
	char const* getDelayPingPongStatusDisplayName();
	char const* getDelaySyncTypeDisplayName();
	void getDelaySyncLevelDisplayName(char* displayName);
	char const* getSidechainDisplayName();

	void displayFilterSettings(bool on, FilterType currentFilterType);
	void displayDelaySettings(bool on);
	void displaySidechainAndReverbSettings(bool on);
	void displayOtherModKnobSettings(uint8_t whichModButton, bool on);

protected:
	// returns whether it succeeded
	bool enableGrain();
	void disableGrain();
	/// Allocates the trio if it has none, else resets it (a trio chosen again starts quiet). @return false if out of
	/// memory, which leaves the mod FX dry (the input passes through) until processFX can allocate it.
	bool enableTrio();
	/// Frees the trio.
	void disableTrio();

private:
	// On interleaved stereo, or on mono, which leaves both channels' state the same
	template <bool kStereo>
	void processDistortion(q31_t* samples, size_t frames, int32_t* postFXVolume, ParamManager* paramManager,
	                       float unit);
	template <bool kStereo>
	void processSmoothDistortion(q31_t* samples, size_t frames, ParamManager* paramManager, float unit);
	template <bool kStereo>
	void processEQ(q31_t* samples, size_t frames, ParamManager* paramManager, int32_t bass, int32_t treble);
	ModelStackWithThreeMainThings* addNoteRowIndexAndStuff(ModelStackWithTimelineCounter* modelStack,
	                                                       int32_t noteRowIndex);
	void switchHPFModeWithOff();
	void switchLPFModeWithOff();

	void processGrainFX(std::span<StereoSample> buffer, int32_t modFXRate, int32_t modFXDepth, int32_t* postFXVolume,
	                    ParamManager* param_manager, bool anySoundComingIn, q31_t verbAmount);
};
