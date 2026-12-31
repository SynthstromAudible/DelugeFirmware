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
#include "board_layout.hpp"
#include "definitions_cxx.hpp"
#include "effects/master_chain.h"
#include "model/clip/clip.h"
#include "model/clip/clip_array.h"
#include "model/instrument/instrument.h"
#include "model/output.h"
#include "model/project_bridge/song_live.h"
#include "model/song/song_view_state.h"
#include "model/timeline_counter.h"
#include "modulation/params/param_manager.h"
#include "modulation/params/structure_follow.h"
#include "playback/clock_timing.h"
#include "processing/players/param_reads.h"
#include "processing/players/player_block.h"
#include "processing/players/sound_player.h"
#include "project/owner_plugin.h"
#include "project/song.h"
#include "project/song_settings.h"
#include "storage/audio/audio_load_context.h"
#include "storage/audio/sample_load_walk.h"
#include "storage/preset_acquisition.h"

#include <etl/string.h>

import std.compat;

import deluge.music.key_change;
import deluge.dsp.core;

class MidiCommand;
namespace deluge::storage {
struct AcquireResult;
}
namespace deluge::edits {
struct StepOpening;
}
class Clip;
class AudioClip;
class Instrument;
class InstrumentClip;
class DetachedRowsSink;
class Synth;
class ParamManagerForTimeline;
class Instrument;
class ParamManagerForTimeline;
class Drum;
class SoundInstrument;
class SoundDrum;
class Action;
class ArrangementRow;
class ArpeggiatorSettings;
class Kit;
class MIDIInstrument;
class NoteRow;
class Output;
class AudioOutput;
class ModelStack;
class ModelStackWithTimelineCounter;
Clip* getCurrentClip();
InstrumentClip* getCurrentInstrumentClip();
AudioClip* getCurrentAudioClip();
Output* getCurrentOutput();
Kit* getCurrentKit();
Instrument* getCurrentInstrument();
OutputType getCurrentOutputType();

#define MAX_NOTES_CHORD_MEM 10

class Song final : public TimelineCounter {
public:
	Song();
	~Song() override;

	/// @brief What plays the song's own params (the master's chain): a track player bound to the song's manager.
	[[nodiscard]] deluge::players::TrackPlayer& track_player() { return trackPlayer_; }
	/// @brief What the master's chain plays from: on the render, the song's track player when it plays @p manager's
	///        sets; else @p manager's reads.
	[[nodiscard]] const deluge::players::ParamReads& reads(const deluge::players::ManagerReads& manager) const {
		if (deluge::players::onRenderTier() && trackPlayer_.plays(manager.manager())) {
			return trackPlayer_;
		}
		deluge::players::noteManagerRead(deluge::players::ManagerReadSite::SongFallback);
		return manager;
	}

	/// @brief How many Songs have been destroyed while the render could still reach them, since boot: the Song was
	///        still currentSong, or a Sound of one of its outputs (a synth, or a kit's sound drum) was still in the
	///        Sound registry. Checked at the top of ~Song's body, before anything is torn down.
	static int32_t songsDestroyedWhileReachable();
	/// @brief How many retired objects (AudioEngine::retiredPending()) were still waiting to be freed when the most
	///        recent Song was constructed: a stopped-clock load or clear must have freed the old song before it builds
	///        the new one, so this reads 0 right after one. Evidence, not state; -1 before any Song is built.
	static int32_t retiredPendingAtLastConstruction();
	bool mayDoubleTempo();
	/// @brief Build the first session Clip if the song has none, on the built-in default synth.
	///
	/// Reads no card: it runs before the interaction tier exists (boot), and in clear-song on a Song that is not yet
	/// current, so the preset that replaces the default synth is asked for later, through @ref blankPresetPending.
	/// @return true if a Clip was created.
	bool ensureAtLeastOneSessionClip();
	/// @brief Take @p acquired -- the preset the blank song asked for -- in place of the default synth.
	///
	/// Does nothing unless the clip still holds that synth, untouched: anything else means the user got there first,
	/// and the delivery's own cleanup deletes the preset nobody took.
	/// Returns whether the preset replaced the default synth, which is then freed.
	bool completeBlankPreset(const deluge::storage::AcquireResult& acquired);

	/// @name The blank song's first preset
	/// @{
	/// Whether this song still wants the first SYNTHS preset in place of its default synth. Cleared by
	/// InstrumentLoad::routine() as it asks for one.
	bool blankPresetPending = false;
	Instrument* blankPresetInstrument = nullptr; ///< The default synth the preset would replace.
	InstrumentClip* blankPresetClip = nullptr;   ///< The clip that synth was built for.
	/// @}
	/// [interaction] -> [render] Set by AudioEngine::songSwapAboutToHappen() before it deletes the sounds that will not
	/// sound until a swap replaces this song; cleared again only if the swap never comes (a failed load). The render's
	/// reverb update reads it and leaves the reverb as it is while it is set. A property of the song, so a swap needs
	/// no write: the incoming song's is clear.
	std::atomic<bool> soundsDeletedForSwap{false};
	void transposeAllScaleModeClips(int32_t interval);
	/// Transposes every scale-mode clip: in key (@p chromatic false) by @p offset scale steps, the mode rotated and
	/// accidentals following their anchors; else by @p offset semitones. Merged-away rows go to @p sink when given.
	void transposeAllScaleModeClips(int32_t offset, bool chromatic, DetachedRowsSink* sink = nullptr);
	bool anyScaleModeClips();
	/// Flattens or sharpens one degree of the scale in all scale mode clips. Accidentals keep their pitch.
	void changeMusicalMode(uint8_t yVisualWithinOctave, int8_t change, DetachedRowsSink* sink = nullptr);
	/// Rotates the scale's intervals by @p change scale steps. @p pendingTranspose is a uniform shift in semitones the
	/// caller applies to every row and to the root afterwards, so accidentals are marked for the key as it will be.
	void rotateMusicalMode(int8_t change, int32_t pendingTranspose = 0, DetachedRowsSink* sink = nullptr);
	/// Changes the musical mode of all scale mode clips: their notes move (NoteRegrouper), and the key's scale becomes
	/// the change's target. @return The first clip's error, whose notes then stay where they were.
	Error replaceMusicalMode(const deluge::music::KeyChange& changes, bool affectMIDITranspose,
	                         deluge::music::AccidentalHandling accidentalHandling, int32_t pendingTranspose = 0,
	                         DetachedRowsSink* sink = nullptr);
	ParamManagerForTimeline* findParamManagerForDrum(Kit* kit, Drum* drum, Clip* stopTraversalAtClip = nullptr);
	void setupPatchingForAllParamManagersForDrum(SoundDrum* drum);
	void setupPatchingForAllParamManagersForInstrument(SoundInstrument* sound);
	void grabVelocityToLevelFromMIDICableAndSetupPatchingForAllParamManagersForInstrument(deluge::midi::Device& cable,
	                                                                                      SoundInstrument* instrument);
	void grabVelocityToLevelFromMIDICableAndSetupPatchingForAllParamManagersForDrum(deluge::midi::Device& cable,
	                                                                                SoundDrum* drum, Kit* kit);
	void grabVelocityToLevelFromMIDICableAndSetupPatchingForEverything(deluge::midi::Device& cable);
	void getCurrentRootNoteAndScaleName(etl::istring& buffer);
	void displayCurrentRootNoteAndScaleName();

	// Scale-related methods

	/// Changes to next applicable scale.
	deluge::music::ScaleChoice cycleThroughScales(DetachedRowsSink* sink = nullptr);
	/// Returns current scale
	/// Changes to requested scale, will return the scale if successful, or nothing if the change
	/// could not be completed.
	std::optional<deluge::music::ScaleChoice> setScale(deluge::music::ScaleChoice newScale,
	                                                   DetachedRowsSink* sink = nullptr);
	/// Changes scale to the requested notes. Returns true if successful. If the notes are not a preset
	/// scale, defines the scale as the new user scale.
	bool setScaleNotes(deluge::music::PitchClassSet newScale, DetachedRowsSink* sink = nullptr);
	/// Learns a user scale from notes in scale mode clips.
	/// Returns true if the song has a user scale.
	/// Sets root note of key. If the previous scale no longer fits, changes to a new implied scale, which
	/// can result in a new user scale being set.
	void setRootNote(int32_t newRootNote, InstrumentClip* clipToAvoidAdjustingScrollFor = nullptr);
	/// Sets the root for a clip being put into scale mode. The clip takes on the key: its notes outside it become
	/// accidentals, and the scale is kept whenever the notes counted fit it (even a user scale), so entering scale mode
	/// does not change the scale. The clip's scroll is left to the caller.
	void setRootNoteForClipEnteringScaleMode(int32_t newRootNote, InstrumentClip& clip);
	/// Returns a PitchClassSet with every pitch in use in scale mode clips, accidentals included, as intervals above
	/// the root.
	deluge::music::PitchClassSet notesInScaleModeClips();
	/// Returns a PitchClassSet with the in-key notes in use in scale mode clips, as intervals above the root: each note
	/// counts as its lineage anchor under @p lineageKey (music/key_change/accidentals.cppm), so an accidental counts as
	/// the in-key note it hangs off. @p clipToSkip, if given, is not counted.
	deluge::music::PitchClassSet anchorsInScaleModeClips(const deluge::music::Key& lineageKey,
	                                                     InstrumentClip* clipToSkip = nullptr);

	/// @brief The set tempo becomes @p newTempoSamples samples per timer tick (at least the shortest tick).
	void setTempoFromNumSamples(double newTempoSamples);
	void setupDefault();
	/// @brief Take the song's own params as its baselines (project::take_song_baselines), binding their store first
	/// where it is not yet, and have the song's set play over them. A load and a new song run it.
	void takeSongBaselines();
	/// @brief Bind the song set to its store in `project.master_params`, seeding the store from the engine's defaults
	/// where the song has none.
	void bindSongParamStore();
	/// @brief The set tempo and the master tempo lane become @p tempoBPM: the lane at the live position, or from a
	///        held arranger pad to its next node.
	void setBPM(float tempoBPM);
	/// @brief The master tempo lane alone becomes @p tempoBPM, as setBPM writes it: folded into the newest step.
	void setTempoLane(float tempoBPM);
	/// @brief The set tempo alone becomes @p tempoBPM at the clock's magnitude.
	void setBPMInner(float tempoBPM);
	/// @return The samples per timer tick @p tempoBPM plays at the clock's magnitude.
	[[nodiscard]] double samplesPerTimerTickAt(float tempoBPM) const;
	/// @return The tempo of metronome value @p whichValue at @p magnitude orders from the song's input magnitude.
	[[nodiscard]] float bpmFromParams(int32_t magnitude, int8_t whichValue) const;
	void deleteSoundsWhichWontSound();
	/// @brief [interaction] Delete a clip the caller has already taken out of this song's arrays. Unless
	///        @p songBeingDestroyedToo, prepares it for destruction and hands it to AudioEngine::retire(), so it is
	///        freed only after the render let go of it: the caller must not touch @p clip afterwards. From ~Song()
	///        (@p songBeingDestroyedToo), destroys it at once.
	void
	deleteClipObject(Clip* clip, bool songBeingDestroyedToo = false,
	                 InstrumentRemoval instrumentRemovalInstruction = InstrumentRemoval::DELETE_OR_HIBERNATE_IF_UNUSED);
	/// @brief The highest suffix a preset navigation visits on MIDI channel @p channel: the highest in use, or the
	///        first free one above all those in use; -1 for none in use and for the MPE zones and the transpose.
	/// @param ignoring A MIDI output left out, as if it were on no channel.
	int32_t getMaxMIDIChannelSuffix(int32_t channel, const Output* ignoring = nullptr);
	void addOutput(Output* output, bool atStart = true);
	void deleteOutputThatIsInMainList(Output* output, bool stopAnyAuditioningFirst = true);
	void markAllInstrumentsAsEdited();
	Instrument* getInstrumentFromPresetSlot(OutputType outputType, int32_t presetNumber, int32_t presetSubSlotNumber,
	                                        char const* name, char const* dirPath, bool searchHibernatingToo = true,
	                                        bool searchNonHibernating = true);
	AudioOutput* getAudioOutputFromName(std::string_view name);
	void setupPatchingForAllParamManagers();
	/// What a replace does with the instrument it replaced.
	enum class ReplacedOutput : uint8_t {
		DeletedOrHibernated, ///< deleted, or kept for the browser to wake when edited (a replace no step holds)
		HandedIn, ///< handed in to the pool, for the step that replaced it to hold (model::replace_track_records)
	};
	void replaceInstrument(Instrument* oldInstrument, Instrument* newInstrument, bool keepNoteRowsWithMIDIInput = true,
	                       ReplacedOutput replaced = ReplacedOutput::DeletedOrHibernated);
	/// Move @p output one place along the output list: towards the end if @p direction >= 0, else towards the start.
	/// The caller has checked there is an output to swap with. (The arranger's output drag.)
	void moveOutput(Output* output, int32_t direction);
	void stopAllMIDIAndGateNotesPlaying();
	void stopAllAuditioning();
	void deleteOrHibernateOutput(Output* output);
	Instrument* getNonAudioInstrumentToSwitchTo(OutputType newOutputType, Availability availabilityRequirement,
	                                            int16_t newSlot, int8_t newSubSlot, bool* instrumentWasAlreadyInSong);
	void removeSessionClipLowLevel(Clip* clip, int32_t clipIndex);
	void changeSwingInterval(int32_t newValue);
	int32_t convertSyncLevelFromFileValueToInternalValue(int32_t fileValue);
	int32_t convertSyncLevelFromInternalValueToFileValue(int32_t internalValue);
	std::string getSongFullPath();
	void setSongFullPath(const char* fullPath);
	/// @return The input tick magnitude the clock plays: the clock scale with its match and sync scaling's offset.
	int32_t getInputTickMagnitude() const { return timing().input_tick_magnitude(); }
	/// @return The input tick magnitude a save writes sync levels against: the settings' as set, with no match.
	[[nodiscard]] int32_t getSavedInputTickMagnitude() const { return settings().input_tick_magnitude(); }
	/// @return The song's settings as set. A read on the render is a fault (util/render_model_writes.h), which reads
	///         the settings as the song published them (model/song/settings_publication.h).
	[[nodiscard]] const deluge::project::SongSettings& settings() const;
	/// @return [audio] [interaction] The song's settings as the tier calling plays them: on the render as the song
	///         published them (model/song/settings_publication.h), off it as set. No fault: for the readers both tiers
	///         run.
	[[nodiscard]] const deluge::project::SongSettings& settings_as_played() const;
	/// @return What the clock plays for this song: the playback handler's clock for the current song, its settings'
	///         for another.
	[[nodiscard]] deluge::playback::ClockTiming timing() const;
	/// @brief [interaction] The settings become @p after where they differ, and the runtime follows them
	///        (bridge::project_song_settings).
	void writeSettings(const deluge::project::SongSettings& after);

	// The project model (deluge::project::Song), which ::Song, the controller, owns
	// (docs/dev/project_model_extraction.md). Named `project` rather than `model` because `model` is already the
	// reverb-model member.
	deluge::project::Song project;
	/// The structural model edits (a cable added, a CC made) the engine sets follow at this song's next publish point.
	deluge::modulation::PendingStructure pendingStructure;
	/// The parts of the song the engine still holds as live objects. Declared after `project`: the master in it plays
	/// its chain record, `project.master_effects`, so it goes first.
	SongLive live;

	// View/UI state that is serialized to the song file (scroll/zoom/layout/triplets/etc.).
	PersistentViewState persistentView;

	// The clock's inside-world magnitude is how many orders of magnitude faster internal ticks are going
	// than input ticks. Used in combination with inputTickScale, which is usually 1, but is different if there's an
	// inputTickScaleClip. So, e.g. if it is 1, the inside world is spinning twice as fast as the external world, so
	// MIDI sync coming in representing an 8th-note would be interpreted internally as a quarter-note (because two
	// internal 8th-notes would have happened, twice as fast, making a quarter-note).
	//
	// Sometimes we do weird stuff to the magnitude for sync-scaling, which would make BPM values look weird. So we
	// keep sync scaling's offset from the BPM separately.

	uint8_t sectionToReturnToAfterSongEnd{};

	bool wasLastInArrangementEditor{};

	/// Set while replaceInstrument() or a load moves an output's clips before its instances: an output's arrangement
	/// instances may not yet play its arrangement-only clips, so the clip walks take those from the song's list.
	bool arrangementClipsMayLackInstances;

	// View/UI state used at runtime but never serialized (selection, transient flags).
	RuntimeViewState runtimeView;

	/// @brief The seed this song's new clips and rows take their colours from (`project::colour_offset_for`); not
	///        saved, so a loaded song starts from `deluge::initial_colour_seed()` as a new one does.
	[[nodiscard]] uint32_t colour_seed() const { return colourSeed_; }
	void set_colour_seed(uint32_t seed) { colourSeed_ = seed; }

	bool getAnyClipsSoloing() const;
	Clip* getCurrentClip();
	void setCurrentClip(Clip* clip) {
		if (runtimeView.currentClip != nullptr) {
			runtimeView.previousClip = runtimeView.currentClip;
		}
		runtimeView.currentClip = clip;
	}
	/// @return [audio] [interaction] The input clock's scale: the sync-scaling clip's length, its factors of two
	///         removed (3 with none). On the render, as the song's settings part has it
	///         (model/song/settings_publication.h).
	uint32_t getInputTickScale();
	/// @return [audio] [interaction] The sync-scaling clip's id, or none. On the render, as the song's settings part
	///         has it.
	[[nodiscard]] std::optional<uint32_t> sync_scaling_clip_id() const;
	Clip* getSyncScalingClip();
	void setInputTickScaleClip(Clip* clip);
	/// @brief Point the input clock's scaling at @p clip, in the engine and the record, with no re-derivation of the
	///        tick magnitude (load, a swap, a deleted clip).
	/// @param clip The clip, or nullptr for none.
	void setSyncScalingClipRaw(Clip* clip);
	/// @brief Give @p clip's value layer, and its rows' records, the bend ranges its expression sets hold where the
	///        file gave none (load).
	/// @param clip The clip.
	void seedBendRangesFromEngine(Clip& clip);
	inline bool isFillModeActive() { return runtimeView.fillModeActive; }
	void changeFillMode(bool on);
	void loadNextSong();
	void setClipLength(Clip* clip, uint32_t newLength, bool mayReSyncClip = true);
	/// @brief [interaction] The data part of a clip length change: the length (and the input tick scale for the clip
	///        that scales it), then a shortening's trims (the lanes' only where the edit has not trimmed them already).
	///        The runtime follows separately (edits::runtime::clip_length_changed).
	void set_clip_length_data(Clip* clip, uint32_t new_length);
	/// @brief [interaction] @p clip's length doubled, its notes repeated into the new half; its lanes are the caller's
	/// to
	///        repeat (edits::MultiplyClip records them).
	void doubleClipLength(InstrumentClip* clip);
	Clip* getClipWithOutput(Output* output, bool mustBeActive = false, Clip* excludeClip = nullptr);
	/// @brief Read the engine's part of a song document; the model's parts are decoded before (bridge::loadSong).
	/// @param reader           The song file reader.
	/// @param timePerTimerTick The tempo the model decoded, applied once the song is read.
	/// @return Error::NONE on success, else the read failure.
	Error readFromFile(Deserializer& reader, uint64_t timePerTimerTick);

	/// @brief Give every output and kit drum of the song that lacks one a durable id, then bind each to its DOM record
	///        (adoptOutput / adoptDrum).
	///
	/// Clips already have an id from construction. Called at load before the param relocation; idempotent.
	void assignMissingIds();

	/// @brief Bind a song-resident drum to the persistent DOM structural store.
	///
	/// Idempotent: returns early if already bound. Mints a durable id via generateNewDrumId() only if the drum has
	/// none, then gets or creates the drum's DocDrum in project.drum_structure, seeds it from the engine drum, and
	/// binds it to the song's model. Called per drum from assignMissingIds (load) and Kit::addDrum (runtime).
	///
	/// @param drum The drum to bind.
	/// @param arrive Whether a drum added to a running song brings what its load made now (its files, its bindings);
	///               false when it is not yet in its kit's pool, to be followed by drum_arrived once it is.
	void adoptDrum(Drum* drum, bool arrive = true);
	/// @brief What a drum added to a running song brings, once it is in its kit's pool: what loading made of its files
	///        reaches its record, and the bindings its preset read the song's table (as adoptDrum does when it
	///        arrives).
	void drum_arrived(Drum& drum);
	/// @brief Bind @p drum to the record its id names, which already holds its state: nothing is minted or seeded from
	/// the drum, a sound's state is handed to the record unchanged (the sound plays it already, Sound::play_record),
	/// and its parked params are found under its id.
	/// @param drum The drum, with the id of a record in project.drum_structure.
	/// @return False when no record holds the id.
	bool bind_drum_record(Drum& drum);
	/// @brief Whether this song's own file is being read: its bindings go into its table once every id is final.
	[[nodiscard]] bool isReadingFromFile() const { return readingFromFile_; }
	/// @brief Drop a drum's structural record when the drum is genuinely destroyed, so the store doesn't accumulate
	///        dead entries.
	///
	/// Guarded like removeDocClip: skipped during whole-song teardown.
	///
	/// @param drum The destroyed drum.
	void removeDocDrum(Drum* drum);

	/// @brief Bind a song-resident output to the persistent DOM identity store.
	///
	/// Idempotent: returns early if already bound. Mints a durable id via generateNewOutputId() only if the output
	/// has none, then gets or creates the output's DocOutput in project.output_structure, seeds it via
	/// Output::seedDocOutputIdentity(), and binds it to the song's model. Called per output from assignMissingIds
	/// (load).
	///
	/// @param output The output to bind.
	void adoptOutput(Output* output);
	/// @brief Drop an output's identity record when the output is genuinely destroyed, so the store doesn't
	///        accumulate dead entries.
	///
	/// Guarded like removeDocDrum: skipped during whole-song teardown.
	///
	/// @param output The destroyed output.
	void removeDocOutput(Output* output);

	void writeToFile(Serializer& writer);
	void loadAllSamples(bool mayActuallyReadFiles = true, deluge::storage::AudioLoadContext* context = nullptr);
	/// @brief Report every audio file the song names to @p visitor, in load order: each output's, then each audio
	///        clip's, with a checkpoint before every clip. Loads nothing.
	void walkSampleDemands(deluge::storage::SampleLoadVisitor& visitor);
	/// @brief Renders every output into @p outputBuffer and feeds the mix recorders, then ticks the song's own params.
	/// @param outputBuffer        Stereo mix buffer to render into.
	/// @param reverbBuffer        Reverb send buffer.
	/// @param sideChainHitPending Pending sidechain hit.
	/// @return The master chain's inputs for the half before the reverb, read before that tick.
	deluge::effects::MasterChainInputs renderAudio(std::span<StereoSample> outputBuffer,
	                                               deluge::dsp::Q<31>* reverbBuffer, int32_t sideChainHitPending);
	/// @brief The set tempo becomes @p newTimeBig samples per timer tick (UQ32.32).
	void setTimePerTimerTick(uint64_t newTimeBig);
	/// @brief The set swing becomes @p amount (-49..49).
	void setSwingAmount(int8_t amount);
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

	void moveInstrumentToHibernationList(Instrument* instrument);
	void deleteOrHibernateOutputIfNoClips(Output* output);
	void removeInstrumentFromHibernationList(Instrument* instrument);
	bool doesOutputHaveActiveClipInSession(Output* output);
	bool doesNonAudioSlotHaveActiveClipInSession(OutputType outputType, int32_t slot, int32_t subSlot = -1);
	/// @param ignoring An output whose clips are left out.
	bool doesNonAudioSlotHaveClipInSession(OutputType outputType, int32_t slot, int32_t subSlot,
	                                       const Output* ignoring = nullptr);
	bool doesOutputHaveAnyClips(Output* output);
	void deleteBackedUpParamManagersForClip(Clip* clip);
	void deleteHibernatingInstrumentWithSlot(OutputType outputType, char const* name);
	void loadCrucialSamplesOnly(deluge::storage::AudioLoadContext* context = nullptr);
	/// @brief As walkSampleDemands(), but only what the active clips need to sound, with no clip checkpoints.
	void walkCrucialSampleDemands(deluge::storage::SampleLoadVisitor& visitor);
	Clip* getSessionClipWithOutput(Output* output, int32_t requireSection = -1, Clip* excludeClip = nullptr,
	                               int32_t* clipIndex = nullptr, bool excludePendingOverdubs = false);
	void restoreClipStatesBeforeArrangementPlay();
	void deleteOrAddToHibernationListOutput(Output* output);
	int32_t getLowestSectionWithNoSessionClipForOutput(Output* output);
	void assertActiveness(ModelStackWithTimelineCounter* modelStack, int32_t endInstanceAtTime = -1);
	[[nodiscard]] bool isClipActive(Clip const* clip) const;
	void sendAllMIDIPGMs();
	void sortOutWhichClipsAreActiveWithoutSendingPGMs(ModelStack* modelStack, int32_t playbackWillStartInArrangerAtPos);
	void deactivateAnyArrangementOnlyClips();
	Clip* getLongestClip(bool includePlayDisabled, bool includeArrangementOnly);
	Clip* getLongestActiveClipWithMultipleOrFactorLength(int32_t targetLength, bool revertToAnyActiveClipIfNone = true,
	                                                     Clip* excludeClip = nullptr);
	int32_t getOutputIndex(Output* output);
	MIDIInstrument* grabHibernatingMIDIInstrument(int32_t newSlot, int32_t newSubSlot);
	/// @brief The first row of @p kit's clips playing @p drum now (InstrumentClip::row_playing): the one holding its
	/// params.
	NoteRow* findNoteRowForDrum(Kit* kit, Drum* drum, Clip* stopTraversalAtClip = nullptr);

	bool anyOutputsSoloingInArrangement;
	bool getAnyOutputsSoloingInArrangement();
	void reassessWhetherAnyOutputsSoloingInArrangement();
	bool isOutputActiveInArrangement(Output* output);
	Output* getOutputFromIndex(int32_t index);

	// --- Stable per-song serial identity for clips/outputs ---
	// Each clip/output carries a persisted serial id (Clip::id / Output::id) from these per-song monotonic counters:
	// a clip takes one at construction, outputs and drums at load (assignMissingIds) or adoption; loaded ids are kept.
	// Unlike the transient positional index, the id survives reorders and reloads, so references (e.g. session macros)
	// can resolve by id instead of position.
	uint32_t generateNewClipId() { return std::to_underlying(project.topology.mint_clip()); }
	/// A new output id: past every id the counter has seen, and one no output record of the song holds (a hibernating
	/// instrument's id is not walked when the counter catches up after a load).
	uint32_t generateNewOutputId() {
		while (project.output_structure.find(outputIdCounter_) != nullptr) {
			outputIdCounter_++;
		}
		return outputIdCounter_++;
	}
	/// The durable id of @p output, a member of this song, minting one first if it has none yet (an output made
	/// since the load gets one only when something needs to name it).
	uint32_t outputIdFor(Output& output) {
		if (!output.id()) {
			output.setId(generateNewOutputId());
		}
		return *output.id();
	}
	/// Gives @p output, joining the song, an id of its own: a new one when it has none, or when it is not bound to the
	/// song's model yet and another output's record holds the id it carries (a preset file can name an id, which only
	/// a song's own outputs should), so two outputs never share a record or a track. A song's read keeps its file's
	/// ids; adoptOutput() settles an id its file names twice.
	void claimOutputId(Output& output);
	/// A new drum id: past every id the counter has seen, and one no drum record of the song holds, so a new drum never
	/// shares a record with a drum the counter has not passed (a hibernating kit's).
	uint32_t generateNewDrumId() {
		while (project.drum_structure.find(drumIdCounter_) != nullptr) {
			drumIdCounter_++;
		}
		return drumIdCounter_++;
	}
	/// Advance the counters past every id seen in the just-loaded song, so newly created objects can't
	/// collide with restored ids. Called once after a load completes.
	void syncSerialIdCountersFromLoaded();
	/// Resolve a serial id to its live object, or nullptr if no object carries that id.
	[[nodiscard]] Clip* clipForId(uint32_t id);
	[[nodiscard]] Output* outputForId(uint32_t id);
	/// Resolve a drum serial id to its live Drum (scanning every Kit's drums), or nullptr if unassigned/absent.
	[[nodiscard]] Drum* drumForId(uint32_t id);

	void ensureAllInstrumentsHaveAClipOrBackedUpParamManager(char const* errorMessageNormal,
	                                                         char const* errorMessageHibernating);
	Error placeFirstInstancesOfActiveClips(int32_t pos);
	void endInstancesOfActiveClips(int32_t pos, bool detachClipsToo = false);
	/// @brief [render] endInstancesOfActiveClips() as the render runs it (PlaybackHandler::endPlaybackRendered()): the
	///        take's instances end here, and the next commit finishes the take (channel::arm_or_end_instance_copies()).
	void endInstancesOfActiveClipsRendered(int32_t pos, bool detachClipsToo = false);
	void clearArrangementBeyondPos(int32_t pos, Action* action);
	void deletingClipInstanceForClip(Output* output, Clip* clip, Action* action, bool shouldPickNewActiveClip);
	bool arrangementHasAnyClipInstances();
	void resumeClipsClonedForArrangementRecording();
	void setParamsInAutomationMode(bool newState);
	bool shouldOldOutputBeReplaced(Clip* clip, bool from_song_view, Availability* availabilityRequirement = nullptr);
	/// @brief Navigate a MIDI or CV output through its channels. A Synth or Kit is acquired by InstrumentLoad and
	///        applied by applyNavigateThroughPresets(); this returns @p output unchanged for one.
	Output* navigateThroughPresetsForInstrument(Output* output, int32_t offset,
	                                            const deluge::edits::StepOpening& opening);
	/// @brief Swap in the Synth or Kit a navigate acquired for @p oldInstrument.
	/// @return The new Instrument, or @p oldInstrument when the acquisition found nothing (its error shown) or landed
	///         on an Instrument already in the song.
	Output* applyNavigateThroughPresets(Instrument* oldInstrument, const deluge::storage::AcquireResult& acquired,
	                                    const deluge::edits::StepOpening& opening);
	void instrumentSwapped(Instrument* newInstrument);
	/// @brief Change @p oldInstrument to a MIDI or CV Instrument. A Synth or Kit is acquired by InstrumentLoad and
	///        applied by applyChangeOutputType(); this returns nullptr for one.
	Instrument* changeOutputType(Instrument* oldInstrument, OutputType newOutputType,
	                             const deluge::edits::StepOpening& opening);
	/// @brief Swap in the Synth or Kit a change-type acquired for @p oldInstrument.
	/// @return The new Instrument, or nullptr when the acquisition failed (its error shown).
	Instrument* applyChangeOutputType(Instrument* oldInstrument, const deluge::storage::AcquireResult& acquired,
	                                  const deluge::edits::StepOpening& opening);
	/// @brief Replaces @p oldInstrument by @p newInstrument for a type change, in the step @p opening opens or joins
	///        (edits::replace_track).
	/// @return @p newInstrument, or nullptr when the replace was refused (its error shown).
	Instrument* replaceForTypeChange(Instrument& oldInstrument, Instrument& newInstrument,
	                                 const deluge::edits::StepOpening& opening);
	AudioOutput* getFirstAudioOutput();
	/// @brief A new audio output named after the song's highest AUDIOn, listed in @p replaceOutput's place, or first;
	///        unlisted when @p list is false (a new track's, which a CreateTrack lists).
	AudioOutput* createNewAudioOutput(Output* replaceOutput = nullptr, bool list = true);
	/// buffer must have at least 5 characters on 7seg, or 30 for OLED
	void getNoteLengthName(etl::istring& buffer, uint32_t noteLength, char const* notesString = "-notes",
	                       bool clarifyPerColumn = false) const;
	/// @brief Puts @p newOutput in @p oldOutput's place on the list, with the track's state and its instances; @p
	///        oldOutput, off the list, goes as @p replaced says.
	void replaceOutputLowLevel(Output* newOutput, Output* oldOutput,
	                           ReplacedOutput replaced = ReplacedOutput::DeletedOrHibernated);
	/// @brief The engine half of @p output leaving the list: no auditioning (unless @p stopAuditioning is false: a read
	///        dropping invalid data), and a kit's rows its own.
	void releaseFromList(Output& output, bool stopAuditioning);
	/// @brief Sets up @p output, woken from the pool onto the list, with no active clip, its synced LFOs resynced.
	void setupWokenOutput(Output& output);
	/// @brief The records follow a replacement the list holds already: @p replacement's track goes to @p place,
	///        @p old's goes. Nothing while the song is read (its records are seeded from its list at its end).
	void followReplacement(Output& old, Output& replacement, int32_t place);
	/// @param undoable A gesture's delete: one undo step (a RemoveClip) when the clip has no arrangement instances and
	///                 its track keeps another clip; otherwise, and for a delete the song makes itself, no undo.
	void removeSessionClip(Clip* clip, int32_t clipIndex, bool forceClipsAboveToMoveVertically = false,
	                       bool undoable = false);
	bool deletePendingOverdubs(Output* onlyWithOutput = nullptr, int32_t* originalClipIndex = nullptr,
	                           bool createConsequencesForOtherLinearlyRecordingClips = false);
	/// @brief [render] deletePendingOverdubs() as the render runs it (Session::endPlaybackRendered()): each overdub it
	///        drops is disarmed and noted for the next commit, which removes it; nothing is written or freed here.
	bool deletePendingOverdubsRendered();
	Clip* getPendingOverdubWithOutput(Output* output);
	Clip* getClipWithOutputAboutToBeginLinearRecording(Output* output);
	Clip* createPendingNextOverdubBelowClip(Clip* clip, int32_t clipIndex, OverDubType newOverdubNature);
	/// @brief [render] createPendingNextOverdubBelowClip() as a launch runs it: the overdub is the clip's staged spare,
	///        noted for the next commit; nothing is cloned, freed or handed in here.
	Clip* createPendingNextOverdubBelowClipRendered(Clip* clip, int32_t clipIndex, OverDubType newOverdubNature);
	/// @brief [interaction] Keeps a next overdub staged for each pending continuous-layering overdub, listed or made
	///        since the last commit, and drops the staged one of a clip no longer pending: the render takes it when the
	///        clip begins recording (createPendingNextOverdubBelowClip), and never clones. Every job's end.
	void restageOverdubSpares();
	bool hasAnyPendingNextOverdubs();
	Output* getNextAudioOutput(int32_t offset, Output* oldOutput, Availability availabilityRequirement);
	void deleteOutput(Output* output);
	void clearRecordingFromReferencesTo(Output* output);
	void retargetRecordingFromReferences(Output* oldOutput, Output* newOutput);
	void cullAudioClipVoice();
	int32_t getYScrollSongViewWithoutPendingOverdubs();
	int32_t removeOutputFromMainList(Output* output, bool stopAnyAuditioningFirst = true);
	/// @brief The arrangement's rows after the track at @p outputIndex left the list: the scroll moves a row where the
	///        track sat nearer the bottom of what the rows show, so the tracks nearer the edge stay still.
	void scrollArrangementAfterTrackLeft(int32_t outputIndex);
	void swapClips(Clip* newClip, Clip* oldClip, int32_t clipIndex);
	Clip* replaceInstrumentClipWithAudioClip(Clip* oldClip, int32_t clipIndex);
	/// @brief An audio clip made from @p oldClip (its timing, colour and, with @p copyMute, mute command), on @p
	/// output,
	///        listed nowhere: not active while playing when @p oldClip plays. Null when there is no room for it.
	/// @param copyMute The clip takes @p oldClip's learned mute command now; false for a caller whose step copies it.
	AudioClip* makeAudioClipFrom(Clip& oldClip, AudioOutput& output, bool copyMute = true);
	void setDefaultVelocityForAllInstruments(uint8_t newDefaultVelocity);
	void midiCableBendRangeUpdatedViaMessage(ModelStack* modelStack, deluge::midi::GroupRef from, int32_t channelOrZone,
	                                         int32_t whichBendRange, int32_t bendSemitones);

	uint32_t getQuarterNoteLength();
	uint32_t getBarLength();
	uint32_t getSixteenthNoteLength();
	ModelStackWithThreeMainThings* setupModelStackWithSongAsTimelineCounter(void* memory);
	ModelStackWithTimelineCounter* setupModelStackWithCurrentClip(void* memory);
	ModelStackWithThreeMainThings* addToModelStack(ModelStack* modelStack);

	// TimelineCounter implementation
	[[nodiscard]] int32_t getLastProcessedPos() const override;
	[[nodiscard]] uint32_t getLivePos() const override;
	[[nodiscard]] int32_t getLoopLength() const override;
	[[nodiscard]] bool isPlayingAutomationNow() const override;
	[[nodiscard]] bool backtrackingCouldLoopBackToEnd() const override;
	[[nodiscard]] int32_t getPosAtWhichPlaybackWillCut(ModelStackWithTimelineCounter const* modelStack) const override;
	[[nodiscard]] ActiveModOwner getActiveModOwner(bool song_or_arranger_root) override;
	void expectEvent() override;
	TimelineCounter* getTimelineCounterToRecordTo() override;

	// START ~ new Automation Arranger View Variables
	/// The param the automation arranger view edits, by its owner's plugin and target; nullopt when none is.
	std::optional<deluge::project::PluginParam> selectedParam;
	int32_t lastSelectedParamShortcutX;
	int32_t lastSelectedParamShortcutY;
	int32_t lastSelectedParamArrayPosition;
	// END ~ new Automation Arranger View Variables

	// Song level transpose control (encoder actions)
	int32_t masterTransposeInterval = 0;
	/// @brief Transpose every scale-mode clip by @p interval (times the master interval, when it is set).
	/// @return Whether any clip is in scale mode: false changes nothing.
	[[nodiscard]] bool transpose(int32_t interval);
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
	void updateBPMFromAutomation();
	/// @brief The tempo automation last played is forgotten: the next tick it plays takes the clock again.
	void forgetAutomatedTempo() { intBPM = 0; }

	float calculateBPM() {
		float timePerTimerTick = getTimePerTimerTickFloat();
		return calculateBPM(timePerTimerTick);
	}
	float calculateBPM(float timePerTimerTick) {

		const int32_t magnitude = timing().inside_world_tick_magnitude();
		if (magnitude > 0) {
			timePerTimerTick *= ((uint32_t)1 << magnitude);
		}
		float tempoBPM = (float)110250 / timePerTimerTick;
		if (magnitude < 0) {
			tempoBPM *= ((uint32_t)1 << (-magnitude));
		}
		return tempoBPM;
	}

	int8_t defaultAudioClipOverdubOutputCloning = -1; // -1 means no default set

	// Threshold
	ThresholdRecordingMode thresholdRecordingMode;

private:
	/// The body of deletePendingOverdubs(): @p kRendered for deletePendingOverdubsRendered(), which only notes.
	template <bool kRendered>
	bool deletePendingOverdubsOn(Output* onlyWithOutput, int32_t* originalClipIndex);
	/// The body of createPendingNextOverdubBelowClip(): @p kRendered for the render's form.
	template <bool kRendered>
	Clip* createPendingNextOverdubOn(Clip* clip, int32_t clipIndex, OverDubType newOverdubNature);
	uint32_t colourSeed_{};
	void changeRootNote(int32_t newRootNote, InstrumentClip* clipToAvoidAdjustingScrollFor,
	                    InstrumentClip* clipEnteringScaleMode);
	void inputTickScalePotentiallyJustChanged(uint32_t oldScale);
	Error readClipsFromFile(Deserializer& reader, ClipArray* clipArray);
	void addInstrumentToHibernationList(Instrument* instrument);
	void deleteAllBackedUpParamManagers();
	void deleteAllBackedUpParamManagersWithClips();
	void deleteAllOutputs(Output** prevPointer);
	void setupClipIndexesForSaving();
	void clearTempoAutomation(float tempoBPM);
	int32_t intBPM{0};

	// Per-song monotonic serial-id counter (clip ids are the topology's: see generateNewClipId). First assigned id is
	// 1; the unassigned state is std::nullopt (Output::id), not a reserved id value.
	uint32_t outputIdCounter_{1};
	/// While a file is read: outputs added then are adopted once ids are known, not as they are added.
	bool readingFromFile_{false};
	/// The output ids this song's read has given out so far: a second output the file names with one gets its own.
	std::vector<uint32_t> outputIdsRead_;
	/// The drum ids this song's read has given out so far: a second drum the file names with one gets its own.
	std::vector<uint32_t> drumIdsRead_;
	uint32_t drumIdCounter_{1};

private:
	deluge::players::TrackPlayer trackPlayer_; ///< plays the song's own params (P5-4a2b2b2)
};

extern Song* currentSong;

/// @brief Report a splice of @p song's output list or pool to the structural-edit probe. Every splice runs inside an
/// AudioExcludedSection, so the render never walks a half-relinked list. Only the current song's lists are walked by
/// the render, so a splice to any other song (one being built by a load, or torn down at reclaim) is not counted. The
/// MIDI mapping index offers only playing outputs' bindings, so a splice marks it stale.
void noteOutputListEdit(const Song* song);

/// @brief Pins the colour seed (see `deluge::pin_colour_seed`) and gives it to the current song, if there is one.
///        Apart from `deluge_seed_noise`, so varying the audio's seed never moves a colour.
extern "C" void deluge_seed_colours(uint32_t seed);
extern Song* preLoadedSong;
/// [interaction] -> [render] Whether preLoadedSong is complete and may be swapped in. preLoadedSong is published while
/// it is still being built (code that runs during loading looks at it), and the render's launch-event swap can run at
/// any tick of a load, so a swap other than the builder's own waits for this. Release-stored true by the builder
/// (SongLoader's arm segment, clearSong()) once the song is complete; cleared by PlaybackHandler::doSongSwap(). Read it
/// (acquire) before preLoadedSong: while it is true, preLoadedSong is non-null and fully written.
extern std::atomic<bool> preLoadedSongIsComplete;
