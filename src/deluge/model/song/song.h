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
#include "gui/colour/rgb.h"
#include "gui/menu_item/reverb/model.h"
#include "io/midi/learned_midi.h"
#include "model/arranger_loop.h"
#include "model/clip/clip.h"
#include "model/clip/clip_array.h"
#include "model/global_effectable/global_effectable_for_song.h"
#include "model/instrument/instrument.h"
#include "model/note/note_locks.h"
#include "model/output.h"
#include "model/scale/musical_key.h"
#include "model/scale/note_set.h"
#include "model/scale/preset_scales.h"
#include "model/scale/scale_change.h"
#include "model/scale/scale_mapper.h"
#include "model/sync.h"
#include "model/time_signature.h"
#include "model/timeline_counter.h"
#include "modulation/params/param.h"
#include "modulation/params/param_manager.h"
#include "storage/flash_storage.h"
#include "util/container/array/ordered_resizeable_array_with_multi_word_key.h"
#include "util/d_string.h"

class MidiCommand;
class Clip;
class AudioClip;
class Instrument;
class InstrumentClip;
class Synth;
class ParamManagerForTimeline;
class Instrument;
class ParamManagerForTimeline;
class Drum;
class SoundInstrument;
class SoundDrum;
class Action;
class ArrangementRow;
class BackedUpParamManager;
class ArpeggiatorSettings;
class Kit;
class MIDIInstrument;
class NoteRow;
class Output;
class AudioOutput;
class ModelStack;
class ModelStackWithTimelineCounter;

namespace deluge::accidentals {
enum class AccidentalHandling;
}
Clip* getCurrentClip();
InstrumentClip* getCurrentInstrumentClip();
AudioClip* getCurrentAudioClip();
Output* getCurrentOutput();
Kit* getCurrentKit();
Instrument* getCurrentInstrument();
OutputType getCurrentOutputType();

class Section {
public:
	LearnedMIDI launchMIDICommand;
	int16_t num_repetitions = 0;
	// Index into defaultClipSectionColours, so the colour can travel with the section when it's moved
	uint8_t colour_index = 0;
	// The time signature of this section's clips, unless a clip has its own (Clip::timeSignatureOverride). Unset, the
	// section follows the song's (Song::timeSignature).
	std::optional<TimeSignature> timeSignature;

	// Resolve this section's colour independently of its current position in the song.
	[[nodiscard]] RGB getColour() const;
};

struct BackedUpParamManager {
	ModControllableAudio* modControllable;
	Clip* clip;
	ParamManager paramManager;
};

#define MAX_NOTES_CHORD_MEM 10

enum SessionMacroKind : int8_t {
	NO_MACRO = 0,
	CLIP_LAUNCH,
	OUTPUT_CYCLE,
	SECTION,
	NUM_KINDS,
};

struct SessionMacro {
	SessionMacroKind kind{NO_MACRO};
	Clip* clip{nullptr};
	Output* output{nullptr};
	uint8_t section{0};
};

class Song final : public TimelineCounter {
public:
	Song();
	~Song() override;

	/// Parameter-lock sets for every Note in this Song's clips (Note::lockSet indexes into this). See note_locks.h.
	deluge::note_locks::Pool noteLocks;

	bool mayDoubleTempo();
	bool ensureAtLeastOneSessionClip();
	void transposeAllScaleModeClips(int32_t interval);
	void transposeAllScaleModeClips(int32_t offset, bool chromatic);
	bool anyScaleModeClips();
	/// Flattens or sharpens one degree of the scale in all scale mode clips. Accidentals keep their pitch.
	void changeMusicalMode(uint8_t yVisualWithinOctave, int8_t change);
	/// Rotates the scale's intervals by a number of scale steps (see the definition). pendingTranspose is a uniform
	/// shift in semitones which the caller is still to apply to every row and to the key's root afterwards (in-key
	/// transposition moves the root to the new mode's), so that accidentals are marked for the key as it will be then.
	void rotateMusicalMode(int8_t change, int32_t pendingTranspose = 0);
	/// Changes the musical mode of all scale mode clips. pendingTranspose is as for rotateMusicalMode(). If this
	/// moves notes between NoteRows or merges rows, the undo history is invalidated.
	void replaceMusicalMode(const ScaleChange& changes, bool affectMIDITranspose,
	                        deluge::accidentals::AccidentalHandling accidentalHandling, int32_t pendingTranspose = 0);
	int32_t getYVisualFromYNote(int32_t yNote, bool inKeyMode);
	int32_t getYVisualFromYNote(int32_t yNote, bool inKeyMode, const MusicalKey& key);
	int32_t incrementYNoteInKey(int32_t yNote, int32_t increment, bool inOctave, bool inKey) const;
	static int32_t incrementYNoteInKey(int32_t yNote, int32_t increment, bool inOctave, const MusicalKey& key);
	static int32_t incrementYNoteNoKey(int32_t yNote, int32_t increment, bool inOctave, const MusicalKey& key);
	int32_t getYNoteFromYVisual(int32_t yVisual, bool inKeyMode);
	int32_t getYNoteFromYVisual(int32_t yVisual, bool inKeyMode, const MusicalKey& key);
	bool mayMoveModeNote(int16_t yVisualWithinOctave, int8_t newOffset);
	ParamManagerForTimeline* findParamManagerForDrum(Kit* kit, Drum* drum, Clip* stopTraversalAtClip = nullptr);
	void setupPatchingForAllParamManagersForDrum(SoundDrum* drum);
	void setupPatchingForAllParamManagersForInstrument(SoundInstrument* sound);
	void grabVelocityToLevelFromMIDICableAndSetupPatchingForAllParamManagersForInstrument(MIDICable& cable,
	                                                                                      SoundInstrument* instrument);
	void grabVelocityToLevelFromMIDICableAndSetupPatchingForAllParamManagersForDrum(MIDICable& cable, SoundDrum* drum,
	                                                                                Kit* kit);
	void grabVelocityToLevelFromMIDICableAndSetupPatchingForEverything(MIDICable& cable);
	void getCurrentRootNoteAndScaleName(StringBuf& buffer);
	void displayCurrentRootNoteAndScaleName();

	// Scale-related methods

	/// Changes to next applicable scale.
	Scale cycleThroughScales();
	/// Returns current scale
	Scale getCurrentScale();
	/// Changes to requested scale, will return the scale if successfull, or NO_SCALE if change
	/// could not be completed.
	Scale setScale(Scale newScale);
	/// Changes scale to the requested notes. Returns true if successful. If the notes are not a preset
	/// scale, defines the scale as the new user scale.
	bool setScaleNotes(NoteSet newScale);
	/// Learns a user scale from notes in scale mode clips.
	void learnScaleFromCurrentNotes();
	/// Returns true if the song has a user scale.
	bool hasUserScale();
	/// Sets root note of key. If the previous scale no longer fits, changes to a new implied scale, which
	/// can result in a new user scale being set. Accidentals don't count for that: see anchorsInScaleModeClips().
	void setRootNote(int32_t newRootNote, InstrumentClip* clipToAvoidAdjustingScrollFor = nullptr);
	/// Sets root note of key for a clip which is being put into scale mode. The clip takes on the key: its notes
	/// outside it become accidentals, and the scale is kept whenever the notes counted fit it (even a user scale), so
	/// that entering scale mode doesn't change the scale. The clip's scroll is left to the caller.
	void setRootNoteForClipEnteringScaleMode(int32_t newRootNote, InstrumentClip* clip);
	/// Returns a NoteSet with every pitch in use in scale mode clips, accidentals included, as intervals above the
	/// root.
	NoteSet notesInScaleModeClips();
	/// Returns a NoteSet with the in-key notes in use in scale mode clips, as intervals above the root: each note
	/// counts as its lineage anchor under lineageKey (see model/scale/accidentals.h), so an accidental counts as the
	/// in-key note it hangs off and not as itself. clipToSkip, if given, isn't counted at all.
	NoteSet anchorsInScaleModeClips(const MusicalKey& lineageKey, InstrumentClip* clipToSkip = nullptr);

	void setTempoFromNumSamples(double newTempoSamples, bool shouldLogAction);
	void setupDefault();
	void setBPM(float tempoBPM, bool shouldLogAction);
	void setTempoFromParams(int32_t magnitude, int8_t whichValue, bool shouldLogAction);
	void deleteSoundsWhichWontSound();
	void writeTemplateSong(const char* templateSong);
	void
	deleteClipObject(Clip* clip, bool songBeingDestroyedToo = false,
	                 InstrumentRemoval instrumentRemovalInstruction = InstrumentRemoval::DELETE_OR_HIBERNATE_IF_UNUSED);
	int32_t getMaxMIDIChannelSuffix(int32_t channel);
	void addOutput(Output* output, bool atStart = true);
	void deleteOutputThatIsInMainList(Output* output, bool stopAnyAuditioningFirst = true);
	void markAllInstrumentsAsEdited();
	Instrument* getInstrumentFromPresetSlot(OutputType outputType, int32_t presetNumber, int32_t presetSubSlotNumber,
	                                        char const* name, char const* dirPath, bool searchHibernatingToo = true,
	                                        bool searchNonHibernating = true);
	AudioOutput* getAudioOutputFromName(std::string_view name);
	void setupPatchingForAllParamManagers();
	/// After reading a file, settles which distortions each thing read runs (ModControllableAudio::distortionMode):
	/// files from before there was a choice get the legacy ones where they use them. It looks at every ParamManager
	/// that goes with each: each Clip's, each kit row's and the backed up ones. With only, just that one: a preset
	/// just read, whose ParamManagers are all backed up
	void resolveLoadedDistortionModes(ModControllableAudio* only = nullptr);
	/// After reading a file, converts what each sound, kit, audio output and the song itself had from an old one
	/// (ModControllableAudio::legacyConversions) in the same ParamManagers, and in their preset baselines. With only,
	/// just that one's
	void convertLegacyParams(ModControllableAudio* only = nullptr);
	void replaceInstrument(Instrument* oldInstrument, Instrument* newInstrument, bool keepNoteRowsWithMIDIInput = true);
	void stopAllMIDIAndGateNotesPlaying();
	void stopAllAuditioning();
	void deleteOrHibernateOutput(Output* output);
	Instrument* getNonAudioInstrumentToSwitchTo(OutputType newOutputType, Availability availabilityRequirement,
	                                            int16_t newSlot, int8_t newSubSlot, bool* instrumentWasAlreadyInSong);
	void removeSessionClipLowLevel(Clip* clip, int32_t clipIndex);
	void changeSwingInterval(int32_t newValue);
	int32_t convertSyncLevelFromFileValueToInternalValue(int32_t fileValue);
	int32_t convertSyncLevelFromInternalValueToFileValue(int32_t internalValue);
	String getSongFullPath();
	void setSongFullPath(const char* fullPath);
	int32_t getInputTickMagnitude() const { return insideWorldTickMagnitude + insideWorldTickMagnitudeOffsetFromBPM; }

	GlobalEffectableForSong globalEffectable;

	ClipArray sessionClips;
	ClipArray arrangementOnlyClips;

	Output* firstOutput;
	Instrument*
	    firstHibernatingInstrument; // All Instruments have inValidState set to false when they're added to this list

	OrderedResizeableArrayWithMultiWordKey backedUpParamManagers;

	uint32_t xZoom[2];  // Set default zoom at max zoom-out;
	int32_t xScroll[2]; // Leave this as signed
	int32_t xScrollForReturnToSongView;
	int32_t xZoomForReturnToSongView;
	bool tripletsOn;
	uint32_t tripletsLevel; // The number of ticks in one of the three triplets

	uint64_t timePerTimerTickBig;
	int32_t divideByTimePerTimerTick;

	// How many orders of magnitude faster internal ticks are going than input ticks. Used in combination with
	// inputTickScale, which is usually 1, but is different if there's an inputTickScaleClip. So, e.g. if
	// insideWorldTickMagnitude is 1, this means the inside world is spinning twice as fast as the external world, so
	// MIDI sync coming in representing an 8th-note would be interpreted internally as a quarter-note (because two
	// internal 8th-notes would have happened, twice as fast, making a quarter-note)
	int32_t insideWorldTickMagnitude;

	// Sometimes, we'll do weird stuff to insideWorldTickMagnitude for sync-scaling, which would make BPM values look
	// weird. So, we keep insideWorldTickMagnitudeOffsetFromBPM
	int32_t insideWorldTickMagnitudeOffsetFromBPM;

	int8_t swingAmount;
	uint8_t swingInterval;

	Section sections[kMaxNumSections];
	// The song's time signature, which a section without its own, and a clip without its own outside a section, have.
	TimeSignature timeSignature;

	MusicalKey key;
	std::bitset<NUM_PRESET_SCALES> disabledPresetScales;

	String name;

	bool affectEntire;

	SessionLayoutType sessionLayout = FlashStorage::defaultSessionLayout;
	bool loopSong = false;
	ArrangerLoop arrangerLoop;
	int32_t songGridScrollX = 0;
	int32_t songGridScrollY = 0;
	int32_t songViewYScroll;
	int32_t arrangementYScroll;

	uint8_t sectionToReturnToAfterSongEnd;

	bool wasLastInArrangementEditor;
	int32_t lastClipInstanceEnteredStartPos; // -1 means we are not "inside" an arrangement. While we're in the
	                                         // ArrangementEditor, it's 0

	bool arrangerAutoScrollModeActive;

	MIDIInstrument* hibernatingMIDIInstrument;

	bool outputClipInstanceListIsCurrentlyInvalid; // Set to true during scenarios like replaceInstrument(), to warn
	                                               // other functions not to look at Output::clipInstances

	bool paramsInAutomationMode;

	bool inClipMinderViewOnLoad; // Temp variable only valid while loading Song

	String dirPath;

	std::array<SessionMacro, 8> sessionMacros{};

	bool getAnyClipsSoloing() const;
	Clip* getCurrentClip();
	void setCurrentClip(Clip* clip) {
		if (currentClip != nullptr) {
			previousClip = currentClip;
		}
		currentClip = clip;
	}
	uint32_t getInputTickScale();
	Clip* getSyncScalingClip();
	void setInputTickScaleClip(Clip* clip);
	inline bool isFillModeActive() { return fillModeActive; }
	void changeFillMode(bool on);
	void loadNextSong();
	void setClipLength(Clip* clip, uint32_t newLength, Action* action, bool mayReSyncClip = true);
	void doubleClipLength(InstrumentClip* clip, Action* action = nullptr);
	Clip* getClipWithOutput(Output* output, bool mustBeActive = false, Clip* excludeClip = nullptr);
	Error readFromFile(Deserializer& reader);
	void writeToFile();
	void loadAllSamples(bool mayActuallyReadFiles = true);
	void renderAudio(std::span<StereoSample> outputBuffer, int32_t* reverbBuffer, int32_t sideChainHitPending);
	Clip* syncScalingClip;
	void setTimePerTimerTick(uint64_t newTimeBig, bool shouldLogAction = false);
	bool hasAnySwing();
	void resyncLFOs(bool reset_state = false);
	void ensureInaccessibleParamPresetValuesWithoutKnobsAreZero(Sound* sound);
	bool areAllClipsInSectionPlaying(int32_t section);
	void turnSoloingIntoJustPlaying(bool getRidOfArmingToo = true);
	void reassessWhetherAnyClipsSoloing();
	float getTimePerTimerTickFloat();
	uint32_t getTimePerTimerTickRounded();
	int32_t getNumOutputs();
	Clip* getNextSessionClipWithOutput(int32_t offset, Output* output, Clip* prevClip);
	bool anyClipsSoloing;

	ParamManager* getBackedUpParamManagerForExactClip(ModControllableAudio* modControllable, Clip* clip,
	                                                  ParamManager* stealInto = nullptr);
	ParamManager* getBackedUpParamManagerPreferablyWithClip(ModControllableAudio* modControllable, Clip* clip,
	                                                        ParamManager* stealInto = nullptr);
	void backUpParamManager(ModControllableAudio* modControllable, Clip* clip, ParamManagerForTimeline* paramManager,
	                        bool shouldStealExpressionParamsToo = false);
	void moveInstrumentToHibernationList(Instrument* instrument);
	void deleteOrHibernateOutputIfNoClips(Output* output);
	void removeInstrumentFromHibernationList(Instrument* instrument);
	bool doesOutputHaveActiveClipInSession(Output* output);
	bool doesNonAudioSlotHaveActiveClipInSession(OutputType outputType, int32_t slot, int32_t subSlot = -1);
	bool doesNonAudioSlotHaveClipInSession(OutputType outputType, int32_t slot, int32_t subSlot);
	bool doesOutputHaveAnyClips(Output* output);
	void deleteBackedUpParamManagersForClip(Clip* clip);
	void deleteBackedUpParamManagersForModControllable(ModControllableAudio* modControllable);
	// In builds with extra error-checking, freezes if parameters the song keeps, in a backup or in a clip of the
	// output, are still bound to the baselines of an owner about to be deleted, which they would read freed. The owner
	// is the output's, or one of its drums.
	void checkNothingBoundToBaselinesOf(ModControllableAudio* owner, Output* output);
	void checkNothingBoundToBaselinesOf(Output* output);
	void deleteHibernatingInstrumentWithSlot(OutputType outputType, char const* name);
	void loadCrucialSamplesOnly();
	Clip* getSessionClipWithOutput(Output* output, int32_t requireSection = -1, Clip* excludeClip = nullptr,
	                               int32_t* clipIndex = nullptr, bool excludePendingOverdubs = false);
	void restoreClipStatesBeforeArrangementPlay();
	void deleteOrAddToHibernationListOutput(Output* output);
	int32_t getLowestSectionWithNoSessionClipForOutput(Output* output, int32_t fallbackSection = 0);
	void assertActiveness(ModelStackWithTimelineCounter* modelStack, int32_t endInstanceAtTime = -1);
	[[nodiscard]] bool isClipActive(Clip const* clip) const;
	void sendAllMIDIPGMs();
	void sortOutWhichClipsAreActiveWithoutSendingPGMs(ModelStack* modelStack, int32_t playbackWillStartInArrangerAtPos);
	void deactivateAnyArrangementOnlyClips();
	Clip* getLongestClip(bool includePlayDisabled, bool includeArrangementOnly);
	Clip* getLongestActiveClipWithMultipleOrFactorLength(int32_t targetLength, bool revertToAnyActiveClipIfNone = true,
	                                                     Clip* excludeClip = nullptr);
	int32_t getOutputIndex(Output* output);
	void setHibernatingMIDIInstrument(MIDIInstrument* newInstrument);
	void deleteHibernatingMIDIInstrument();
	MIDIInstrument* grabHibernatingMIDIInstrument(int32_t newSlot, int32_t newSubSlot);
	NoteRow* findNoteRowForDrum(Kit* kit, Drum* drum, Clip* stopTraversalAtClip = nullptr);

	bool anyOutputsSoloingInArrangement;
	bool getAnyOutputsSoloingInArrangement();
	void reassessWhetherAnyOutputsSoloingInArrangement();
	bool isOutputActiveInArrangement(Output* output);
	Output* getOutputFromIndex(int32_t index);
	void ensureAllInstrumentsHaveAClipOrBackedUpParamManager(char const* errorMessageNormal,
	                                                         char const* errorMessageHibernating);
	Error placeFirstInstancesOfActiveClips(int32_t pos);
	void endInstancesOfActiveClips(int32_t pos, bool detachClipsToo = false);
	void clearArrangementBeyondPos(int32_t pos, Action* action);
	void deletingClipInstanceForClip(Output* output, Clip* clip, Action* action, bool shouldPickNewActiveClip);
	bool arrangementHasAnyClipInstances();
	void resumeClipsClonedForArrangementRecording();
	void setParamsInAutomationMode(bool newState);
	bool shouldOldOutputBeReplaced(Clip* clip, Availability* availabilityRequirement = nullptr);
	Output* navigateThroughPresetsForInstrument(Output* output, int32_t offset, Clip* displayClip = nullptr);
	void instrumentSwapped(Instrument* newInstrument);
	Instrument* changeOutputType(Instrument* oldInstrument, OutputType newOutputType);
	AudioOutput* getFirstAudioOutput();
	AudioOutput* createNewAudioOutput(Output* replaceOutput = nullptr);
	/// buffer must have at least 5 characters on 7seg, or 30 for OLED
	void getNoteLengthName(StringBuf& buffer, uint32_t noteLength, char const* notesString = "-notes",
	                       bool clarifyPerColumn = false) const;
	void replaceOutputLowLevel(Output* newOutput, Output* oldOutput);
	void removeSessionClip(Clip* clip, int32_t clipIndex, bool forceClipsAboveToMoveVertically = false);
	bool deletePendingOverdubs(Output* onlyWithOutput = nullptr, int32_t* originalClipIndex = nullptr,
	                           bool createConsequencesForOtherLinearlyRecordingClips = false);
	Clip* getPendingOverdubWithOutput(Output* output);
	Clip* getClipWithOutputAboutToBeginLinearRecording(Output* output);
	Clip* createPendingNextOverdubBelowClip(Clip* clip, int32_t clipIndex, OverDubType newOverdubNature);
	bool hasAnyPendingNextOverdubs();
	Output* getNextAudioOutput(int32_t offset, Output* oldOutput, Availability availabilityRequirement);
	void deleteOutput(Output* output);
	void clearRecordingFromReferencesTo(Output* output);
	void retargetRecordingFromReferences(Output* oldOutput, Output* newOutput);
	void cullAudioClipVoice();
	int32_t getYScrollSongViewWithoutPendingOverdubs();
	int32_t removeOutputFromMainList(Output* output, bool stopAnyAuditioningFirst = true);
	void swapClips(Clip* newClip, Clip* oldClip, int32_t clipIndex);
	Clip* replaceInstrumentClipWithAudioClip(Clip* oldClip, int32_t clipIndex);
	void setDefaultVelocityForAllInstruments(uint8_t newDefaultVelocity);
	void midiCableBendRangeUpdatedViaMessage(ModelStack* modelStack, MIDICable& cable, int32_t channelOrZone,
	                                         int32_t whichBendRange, int32_t bendSemitones);
	Error addInstrumentsToFileItems(OutputType outputType);

	uint32_t getQuarterNoteLength();
	uint32_t getBarLength();
	uint32_t getSixteenthNoteLength();
	ModelStackWithThreeMainThings* setupModelStackWithSongAsTimelineCounter(void* memory);
	ModelStackWithTimelineCounter* setupModelStackWithCurrentClip(void* memory);
	ModelStackWithThreeMainThings* addToModelStack(ModelStack* modelStack);
	/// Gets a modelstack with the song-global unpatched param paramID.
	/// used in performance view and in automation arranger view
	ModelStackWithAutoParam* getModelStackWithParam(ModelStackWithThreeMainThings* modelStack, int32_t paramID);

	// TimelineCounter implementation
	[[nodiscard]] int32_t getLastProcessedPos() const override;
	[[nodiscard]] uint32_t getLivePos() const override;
	[[nodiscard]] int32_t getLoopLength() const override;
	[[nodiscard]] bool isPlayingAutomationNow() const override;
	[[nodiscard]] bool backtrackingCouldLoopBackToEnd() const override;
	[[nodiscard]] int32_t getPosAtWhichPlaybackWillCut(ModelStackWithTimelineCounter const* modelStack) const override;
	void getActiveModControllable(ModelStackWithTimelineCounter* modelStack) override;
	void expectEvent() override;
	TimelineCounter* getTimelineCounterToRecordTo() override;

	// Reverb params to be stored here between loading and song being made the active one
	dsp::Reverb::Model model;
	float reverbRoomSize;
	float reverbHPF;
	float reverbLPF;
	float reverbDamp;
	float reverbWidth;
	int32_t reverbPan;
	int32_t reverbSidechainVolume;
	int32_t reverbSidechainShape;
	int32_t reverbSidechainAttack;
	int32_t reverbSidechainRelease;
	SyncLevel reverbSidechainSync;
	// Where the reverb send bus goes: the Deluge's own reverb, or out to a multitrack USB bus or channel, numbered as a
	// track's USB routing. Kept whether or not this USB session is multitrack
	uint8_t reverbSendUSBRouting = 0;

	// START ~ new Automation Arranger View Variables
	int32_t lastSelectedParamID; // last selected Parameter to be edited in Automation Arranger View
	deluge::modulation::params::Kind
	    lastSelectedParamKind; // 0 = patched, 1 = unpatched, 2 = global effectable, 3 = none
	int32_t lastSelectedParamShortcutX;
	int32_t lastSelectedParamShortcutY;
	int32_t lastSelectedParamArrayPosition;
	// END ~ new Automation Arranger View Variables

	// Song level transpose control (encoder actions)
	void commandTranspose(int32_t interval);
	int32_t masterTransposeInterval = 0;
	void transpose(int32_t interval);
	void adjustMasterTransposeInterval(int32_t interval);
	void displayMasterTransposeInterval();

	// MIDI controlled song transpose
	bool hasBeenTransposed = 0;
	int16_t transposeOffset = 0;

	int32_t countAudioVoices() const;

	// Chord memory
	uint8_t chordMemNoteCount[kDisplayHeight] = {0};
	uint8_t chordMem[kDisplayHeight][MAX_NOTES_CHORD_MEM] = {0};

	// Tempo automation
	void clearTempoAutomation();
	void updateBPMFromAutomation(bool force = false);
	// Set the clock directly, as tap tempo and tempo from an audio clip do. The clock itself stays
	// exact. Unautomated tempo's scalar follows, as for an encoder edit, so leaving arrangement
	// playback keeps this tempo. Automated tempo's scalar is left as it was, as the automation holds
	// absolute tempos, so leaving arrangement playback returns to the scalar's tempo. Each returns
	// the scalar before, for the undo record.
	int64_t setClockTempo(uint64_t newTimeBig);
	int64_t setClockTempoFromNumSamples(double newTempoSamples);
	// Restore an exact clock for undo, once the tempo scalar is restored. Automation playback
	// sets the clock again only when the automated tempo differs from it.
	void restoreClockTempo(uint64_t timePerTimerTick);

	float calculateBPM() {
		float timePerTimerTick = getTimePerTimerTickFloat();
		return calculateBPM(timePerTimerTick);
	}
	float calculateBPM(float timePerTimerTick) {

		if (insideWorldTickMagnitude > 0) {
			timePerTimerTick *= ((uint32_t)1 << (insideWorldTickMagnitude));
		}
		float tempoBPM = (float)110250 / timePerTimerTick;
		if (insideWorldTickMagnitude < 0) {
			tempoBPM *= ((uint32_t)1 << (-insideWorldTickMagnitude));
		}
		return tempoBPM;
	}

	int8_t defaultAudioClipOverdubOutputCloning = -1; // -1 means no default set

	// Threshold
	void changeThresholdRecordingMode(int8_t offset);
	void displayThresholdRecordingMode();
	ThresholdRecordingMode thresholdRecordingMode;

private:
	void changeRootNote(int32_t newRootNote, InstrumentClip* clipToAvoidAdjustingScrollFor,
	                    InstrumentClip* clipEnteringScaleMode);
	// The tempo, in hundredths of a BPM, which the clock currently plays.
	int32_t clockTempo();
	void followClockWithTempoScalar();
	void clockTempoSetDirectly();
	ScaleMapper scaleMapper;
	NoteSet userScaleNotes;
	bool fillModeActive;
	Clip* currentClip = nullptr;
	Clip* previousClip = nullptr; // for future use, maybe finding an instrument clip or something
	void inputTickScalePotentiallyJustChanged(uint32_t oldScale);
	Error readClipsFromFile(Deserializer& reader, ClipArray* clipArray);
	void addInstrumentToHibernationList(Instrument* instrument);
	void deleteAllBackedUpParamManagers(bool shouldAlsoEmptyVector = true);
	void deleteAllBackedUpParamManagersWithClips();
	void deleteAllOutputs(Output** prevPointer);
	void setupClipIndexesForSaving();
	void setBPMInner(float tempoBPM, bool shouldLogAction);
	void clearTempoAutomation(float tempoBPM);
	int32_t intBPM{0};
};

extern Song* currentSong;
extern Song* preLoadedSong;
// preLoadedSong is published while it is still being built (code that runs during loading looks at it), so a swap to it
// must also wait for this, which the loader sets once the Song is complete. Cleared by doSongSwap().
extern bool preLoadedSongIsComplete;
