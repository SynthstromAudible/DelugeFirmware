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
#include "base/function_ref.h"
#include "definitions_cxx.hpp"
#include "io/midi/learned_midi.h"
#include "model/clip/clip.h"
#include "model/note/note.h"
#include "model/note/note_row_vector.h"
#include "model/timeline_counter.h"
#include "modulation/arpeggiator.h"
#include "modulation/params/param_manager.h"
#include "modulation/params/staged_repeat.h"
#include "processing/players/clip_player.h"
#include "project/doc_note_row.h"
#include "project/keyboard_state.h"
#include "project/topology/ids.h"

import std.compat;

import deluge.music.key_change;
import deluge.ui.gfx.color;
import deluge.dsp.core;

struct DetachedRow;
class Song;

class NoteRow;
class InstrumentClip;
class Instrument;
namespace deluge::project {
struct ClipModes;
} // namespace deluge::project
namespace deluge::model {
struct ClipRows;
} // namespace deluge::model
namespace deluge::storage {
struct AcquireResult;
struct AcquireWalkSpec;
} // namespace deluge::storage
class Drum;
using StereoSample = deluge::dsp::StereoSample;
class ParamManagerForTimeline;
class Sound;
class Action;
class ParamManagerForTimeline;
class ModelStackWithTimelineCounter;
class ModelStackWithModControllable;
class ModelStackWithNoteRow;

enum class VerticalNudgeType { ROW, OCTAVE };

namespace deluge::edits {
struct StepOpening;
class AddNoteRow;
class RemoveNoteRow;
} // namespace deluge::edits

class InstrumentClip final : public Clip {
public:
	InstrumentClip(Song& song, bool initViewFromSong = true, uint32_t loadedId = 0);
	~InstrumentClip() override;
	void increaseLengthWithRepeats(ModelStackWithTimelineCounter* modelStack, int32_t newLength,
	                               IndependentNoteRowLengthIncrease independentNoteRowInstruction,
	                               bool completelyRenderOutIterationDependence = false,
	                               bool repeatLanes = true) override;
	void halveNoteRowsWithIndependentLength(ModelStackWithTimelineCounter* modelStack);
	void repeatOrChopToExactLength(ModelStackWithTimelineCounter* modelStack, int32_t newLength);
	void processCurrentPos(ModelStackWithTimelineCounter* modelStack, uint32_t posIncrement) override;
	deluge::ui::gfx::Color getMainColourFromY(int32_t yNote, int8_t);
	void stopAllNotesPlaying(ModelStackWithTimelineCounter* modelStack, bool actuallySoundChange = true);
	void resumePlayback(ModelStackWithTimelineCounter* modelStack, bool mayMakeSound = true) override;
	void setPos(ModelStackWithTimelineCounter* modelStack, int32_t newPos,
	            bool useActualPosForParamManagers = true) override;
	/// @brief Moves a scale-mode clip's notes for a scale change (see NoteRegrouper), and adjusts yScroll for the new
	///        scale's size.
	/// @param pendingTranspose A uniform shift in semitones the caller applies to every row and to the key's root
	/// after.
	/// @param detached         Receives the rows a merge takes away, whole; null to free them.
	/// @return Whether rows were restructured (a note changed row, or rows merged); the error, with the notes as they
	///         were, when there was no room to plan the moves.
	std::expected<bool, Error> replaceMusicalMode(const deluge::music::KeyChange& changes,
	                                              ModelStackWithTimelineCounter* modelStack,
	                                              deluge::music::AccidentalHandling accidentalHandling,
	                                              int32_t pendingTranspose = 0,
	                                              std::vector<DetachedRow>* detached = nullptr);
	/// Adds, as intervals above @p key's root, every pitch this clip has notes on. Changes nothing.
	void seeWhatNotesWithinOctaveArePresent(deluge::music::PitchClassSet&, deluge::music::Key) const;
	/// @brief Like seeWhatNotesWithinOctaveArePresent(), but adds what each note hangs off rather than its pitch: its
	///        lineage anchor under @p lineageKey (music/key_change/accidentals.cppm), as an interval above @p key's
	///        root. So an accidental counts as the in-key note it is displayed on, and a note whose anchor is not in @p
	///        lineageKey counts for nothing. Changes nothing.
	void seeWhatAnchorsWithinOctaveArePresent(deluge::music::PitchClassSet& anchorsWithinOctavePresent,
	                                          const deluge::music::Key& key,
	                                          const deluge::music::Key& lineageKey) const;
	/// @return The pitch whose row @p yNote is drawn on: the in-key note below it in a sharp key, above it in a flat
	///         key; @p yNote itself when in key, or when this clip is not in scale mode.
	int32_t getDisplayAnchorYNote(int32_t yNote, Song* song);
	void transpose(int32_t, ModelStackWithTimelineCounter* modelStack);
	/// Returns false, changing nothing, if the transpose would leave the playable note range.
	/// A scale clip nudged by scale degrees moves its notes as a scale change does (accidentals follow their anchor,
	/// rows may merge, the merged-away ones into @p detached when given).
	bool nudgeNotesVertically(int32_t direction, VerticalNudgeType, ModelStackWithTimelineCounter* modelStack,
	                          std::vector<DetachedRow>* detached = nullptr);
	void expectNoFurtherTicks(Song* song, bool actuallySoundChange = true) override;
	Error clone(ModelStackWithTimelineCounter* modelStack, bool shouldFlattenReversing = false,
	            uint32_t clone_id = 0) const override;
	NoteRow* createNewNoteRowForYVisual(int32_t, Song* song);
	/// @brief A new row for @p pitch, which has none: in a scale-mode clip a pitch outside the scale gets a row of its
	///        own, an accidental, never the in-scale row it is drawn on.
	/// @return The new row; null when RAM is short.
	NoteRow* create_note_row_for_pitch(int32_t pitch);
	/// @brief The notes of a finished take: a note at or past the end leaves its row for @p moved_out (quantized
	///        forward to the end, it belongs to the next overdub); a row its finish found auditioned and that lost
	///        none has its last note lengthened to the end. Writes this clip's rows only.
	void finish_take_notes(deluge::base::function_ref<void(const NoteRow&, const Note&)> moved_out);
	int32_t getYVisualFromYNote(int32_t, Song* song);
	int32_t getYNoteFromYVisual(int32_t, Song* song);
	int32_t getYNoteFromYDisplay(int32_t yDisplay, Song* song);
	int32_t getNumNoteRows();
	void ensureInaccessibleParamPresetValuesWithoutKnobsAreZero(ModelStackWithTimelineCounter* modelStack,
	                                                            Sound* sound);
	bool deleteSoundsWhichWontSound(Song* song) override;
	void parkMidiLanes(ParamManagerForTimeline* newOne);
	void takeParkedMidiLanes(ModelStackWithModControllable* modelStack, Output* midiOutput);
	int32_t getNoteRowId(NoteRow* noteRow, int32_t noteRowIndex);
	/// @brief The id of the row the ModelStack names by @p stack_id (a kit's row index, a synth's y), for a record that
	///        must find its row again after the rows move.
	/// @return The row's id; none when no row is named or it has none.
	[[nodiscard]] std::optional<deluge::project::NoteRowId> row_id_at(int32_t stack_id);
	/// @brief The row whose id is @p row_id, and its place among the rows now; nullptr when the clip holds none.
	[[nodiscard]] NoteRow* find_row(deluge::project::NoteRowId row_id, int32_t* place = nullptr);
	NoteRow* getNoteRowFromId(int32_t id);
	/// Return true if successfully shifted. Instrument clips always succeed
	bool shiftHorizontally(ModelStackWithTimelineCounter* modelStack, int32_t amount,
	                       bool shiftSequenceAndMPE) override;
	bool isEmpty() override;
	/// @brief Whether a change to or from a kit is refused for notes: @p clip, when given, or @p output, when given,
	///        holds some. Says "Clip not empty" when it does.
	/// @param clip   The clip changing type, or nullptr to ask only of the track.
	/// @param output The track it changes, or nullptr to ask only of the clip.
	/// @return Whether the change is refused.
	static bool refusedForNotes(InstrumentClip* clip, Output* output);
	bool containsAnyNotes();
	ModelStackWithNoteRow* getNoteRowOnScreen(int32_t yDisplay, ModelStackWithTimelineCounter* modelStack);
	NoteRow* getNoteRowOnScreen(int32_t yDisplay, Song* song, int32_t* getIndex = nullptr);
	void recordNoteOn(ModelStackWithNoteRow* modelStack, int32_t velocity, bool forcePos0 = false,
	                  int16_t const* mpeValuesOrNull = nullptr, int32_t fromMIDIChannel = MIDI_CHANNEL_NONE);
	void recordNoteOff(ModelStackWithNoteRow* modelStack, int32_t velocity = kDefaultLiftValue);

	void copyBasicsFrom(Clip const* otherClip) override;

	ArpeggiatorSettings arpSettings;
	/// The loop length a pre-V2.0 file's MIDI clip had when its `modKnobs` was read (0: none read, or no length yet):
	/// the song's bind fixes the CC lanes in the model with it (project::fix_pre_v2_cc_lanes), then clears it.
	int32_t preV2CcLoopLength{0};

	/// Whether this clip's CC lanes are parked in the model (it left a MIDI track), for its return to one to take them.
	bool midi_lanes_parked_ = false;
	/// The CC lanes the MIDI preset this clip plays gave it, with the values given: the next preset change takes away
	/// those still unedited (MIDIParamCollection::withdrawPresetValues()).
	std::vector<std::pair<uint8_t, int32_t>> presetCcValuesGiven_;

	/// @return Whether this clip's rows step through the song's scale: its mode record's. Probably don't quiz this
	/// directly - call isScaleModeClip() instead.
	[[nodiscard]] bool in_scale_mode() const;
	/// @brief This clip's rows step through the song's scale (@p on) or every semitone: a write of its mode record.
	void set_in_scale_mode(bool on);

	int32_t yScroll;

	// TODO: Unscope this once namespacing is done
	deluge::project::KeyboardState keyboardState;

	LearnedMIDI soundMidiCommand; // This is now handled by the Instrument, but for loading old songs, we need to
	                              // capture and store this

	NoteRowVector noteRows;
	/// The table the render plays this clip's rows from (deluge::model::RowPublishing), owned by the clip; swapped by
	/// the render as it takes a batch.
	std::atomic<deluge::model::ClipRows*> played_rows{nullptr};
	/// @return The clip's play state, render-owned (processing/players/clip_player.h).
	[[nodiscard]] deluge::players::ClipPlayer& player() noexcept { return player_; }
	/// @brief [interaction] Tells the row list whether the render walks it in the model: a kit's rows, a take's and an
	///        arrangement-only clip's (which an arrangement recording may walk), not a melodic session clip's, which
	///        it plays as published once it has handed the render a table. Its edits hold the render only while it
	///        does (NoteRowVector::render_walks()). Walked too where @p take_source: a take reads its source's rows on
	///        the render (RowPublishing::point_heard() finds the sources).
	void sync_row_list_walk(bool take_source = false) noexcept;
	/// @return Whether the render walks the row list in the model however the clip publishes it: a kit's, a take's,
	///         a linearly recording clip's and an arrangement-only clip's (a take's source's is RowPublishing's call).
	[[nodiscard]] bool render_needs_row_list() const noexcept;
	/// @brief [render] For a row list it does not walk: the rows' sets seek where their rows now play, through the
	///        instrument's row blocks (ActiveClipSets::seek_rows_of()), in place of the rows' managers.
	/// @return Whether it did (false: the caller walks the rows' managers).
	bool seek_published_row_sets();
	/// [interaction] The table a list the render does not walk last had its rows pointed at (model::point_rows()):
	/// the interaction tier points them at each table the render takes.
	const deluge::model::ClipRows* heard_rows{nullptr};
	[[nodiscard]] const deluge::players::ClipPlayer& player() const noexcept { return player_; }
	/// [interaction] The newest table handed over for this clip, taken or not: what the next one shares rows with.
	/// Never read on the render.
	deluge::model::ClipRows* newest_rows{nullptr};

	/// An arrangement take's repeats while it records (deluge::modulation::catchUpArrangementTakes()).
	deluge::modulation::TakeRepeats repeats;

	bool wrapEditing;
	uint32_t wrapEditLevel{};

	// These *only* store a valid preset number for the instrument-types that the Clip is not currently on
	int8_t backedUpInstrumentSlot[4]{};
	int8_t backedUpInstrumentSubSlot[4]{};
	std::string backedUpInstrumentName[2]{};
	std::string backedUpInstrumentDirPath[2]{};

	bool affectEntire;

	bool onKeyboardScreen;

	uint8_t midiBank; // 128 means none
	uint8_t midiSub;  // 128 means none
	uint8_t midiPGM;  // 128 means none

	OutputType outputTypeWhileLoading; // For use only while loading song

	void lengthChanged(ModelStackWithTimelineCounter* modelStack, int32_t oldLength) override;
	NoteRow* createNewNoteRowForKit(ModelStackWithTimelineCounter* modelStack, bool atStart,
	                                int32_t* getIndex = nullptr);
	Error changeInstrument(ModelStackWithTimelineCounter* modelStack, Instrument* newInstrument,
	                       ParamManagerForTimeline* paramManager, InstrumentRemoval instrumentRemovalInstruction,
	                       InstrumentClip* favourClipForCloningParamManager = nullptr,
	                       bool keepNoteRowsWithMIDIInput = true, bool giveMidiAssignmentsToNewInstrument = false);
	void detachFromOutput(ModelStackWithTimelineCounter* modelStack, bool shouldRememberDrumName,
	                      bool shouldDeleteEmptyNoteRowsAtEndOfList = false, bool shouldRetainLinksToSounds = false,
	                      bool keepNoteRowsWithMIDIInput = true, bool shouldGrabMidiCommands = false,
	                      bool shouldBackUpExpressionParamsToo = true) override;
	void assignDrumsToNoteRows(ModelStackWithTimelineCounter* modelStack, bool shouldGiveMIDICommandsToDrums = false,
	                           int32_t numNoteRowsPreviouslyDeletedFromBottom = 0);
	void unassignAllNoteRowsFromDrums(ModelStackWithTimelineCounter* modelStack, bool shouldRememberDrumNames,
	                                  bool shouldRetainLinksToSounds, bool shouldGrabMidiCommands,
	                                  bool shouldBackUpExpressionParamsToo);
	Error readFromFile(Deserializer& reader, Song* song) override;
	void readShellFromTree(const deluge::serialization::Value& clipNode) override;
	void writeDataToFile(Serializer& writer, Song* song) override;
	void prepNoteRowsForExitingKitMode(Song* song);
	void deleteNoteRow(ModelStackWithTimelineCounter* modelStack, int32_t i);
	/// @brief Takes the row at @p index out of the clip whole (notes, param manager, settings), unbound from the
	///        document. The caller stops its note first.
	[[nodiscard]] NoteRow detachNoteRowAtIndex(int32_t index);
	/// @brief Puts @p row back into the clip at its pitch's place, bound to the document.
	/// @return The row in the clip, or null with @p row untouched when there was no room.
	/// @brief Puts @p row back among the clip's rows, at its y.
	/// @param id The id it held, which it keeps; none for a new id.
	/// @return The row, or null with no room.
	NoteRow* attachNoteRow(NoteRow&& row, std::optional<deluge::project::NoteRowId> id = std::nullopt);
	/// @brief [interaction] Makes a melodic row at @p y again, bound under @p id (not a new one): an undo bringing back
	///        a row that is gone.
	/// @return The row; null for a kit clip, a y another row holds, or no room.
	NoteRow* make_row_at(int32_t y, deluge::project::NoteRowId id);
	/// @brief [interaction] Makes a melodic row at @p y under a new id: a write that needs a row where none is.
	/// @return The row; null for a kit clip, a y another row holds, or no room.
	NoteRow* make_row_at(int32_t y);
	int16_t getTopYNote();
	int16_t getBottomYNote();
	uint32_t getWrapEditLevel();
	ModelStackWithNoteRow* getNoteRowForYNote(int32_t yNote, ModelStackWithTimelineCounter* modelStack);
	NoteRow* getNoteRowForYNote(int32_t, int32_t* getIndex = nullptr);
	/// @brief The row of @p drum: on the interaction tier the row whose link names it, else (the render, or a clip with
	///        no records) the row playing it (row_playing).
	NoteRow* getNoteRowForDrum(Drum* drum, int32_t* getIndex = nullptr);
	/// @brief The row playing @p drum now, which holds its params: the rows' cached drums. A row whose link has moved
	///        to the drum but that the reconciler has not given it yet does not play it.
	NoteRow* row_playing(Drum* drum, int32_t* getIndex = nullptr);
	/// @brief The row at @p yNote, made if there is none. Never changes the scale: a pitch outside a scale-mode clip's
	///        scale gets a row of its own, an accidental.
	ModelStackWithNoteRow* getOrCreateNoteRowForYNote(int32_t yNote, ModelStackWithTimelineCounter* modelStack);

	bool hasSameInstrument(InstrumentClip* otherClip);
	bool isScaleModeClip();
	bool allowNoteTails(ModelStackWithNoteRow* modelStack);
	Error setAudioInstrument(Instrument* newInstrument, Song* song, bool shouldNotifyInstrument,
	                         ParamManager* newParamManager, InstrumentClip* favourClipForCloningParamManager = nullptr);

	void expectEvent() override;
	int32_t getDistanceToNextNote(const Note* givenNote, ModelStackWithNoteRow* modelStack);
	void reGetParameterAutomation(ModelStackWithTimelineCounter* modelStack) override;
	void stopAllNotesForMIDIOrCV(ModelStackWithTimelineCounter* modelStack);
	void sendMIDIPGM();
	void clear(Action* action, ModelStackWithTimelineCounter* modelStack, bool clearAutomation,
	           bool clearSequenceAndMPE) override;
	bool doesProbabilityExist(int32_t apartFromPos, int32_t probability, int32_t secondProbability = -1);
	void clearArea(ModelStackWithTimelineCounter* modelStack, int32_t startPos, int32_t endPos);
	ScaleType getScaleType();
	void backupPresetSlot();
	void setPosForParamManagers(ModelStackWithTimelineCounter* modelStack, bool useActualPos = true) override;
	ModelStackWithNoteRow* getNoteRowForDrumName(ModelStackWithTimelineCounter* modelStack, char const* name);
	Error undoDetachmentFromOutput(ModelStackWithTimelineCounter* modelStack) override;
	Error setNonAudioInstrument(Instrument* newInstrument, Song* song, ParamManager* newParamManager = nullptr);
	Error setInstrument(Instrument* newInstrument, Song* song, ParamManager* newParamManager,
	                    InstrumentClip* favourClipForCloningParamManager = nullptr);
	void deleteOldDrumNames();
	void ensureScrollWithinKitBounds();
	bool isScrollWithinRange(int32_t scrollAmount, int32_t newYNote);
	Error appendClip(ModelStackWithTimelineCounter* thisModelStack,
	                 ModelStackWithTimelineCounter* otherModelStack) override;
	/// @brief Call @p visit with each param manager of this take that a repeat at @p offset of the clip
	///        @p otherModelStack names appends to, the source's paired one, and the append's arguments: as
	///        the interaction tier appends them (deluge::modulation::catchUpArrangementTakes()).
	/// @brief Call @p visit with each note row of this take whose source row has its own length (@p ownLength), or
	///        with each of the rest (they repeat with the clip), and that source row, each in its own stacks.
	void forEachRowWithOwnLength(
	    ModelStackWithTimelineCounter* thisModelStack, ModelStackWithTimelineCounter* otherModelStack,
	    deluge::base::function_ref<void(NoteRow&, ModelStackWithNoteRow*, ModelStackWithNoteRow*)> visit,
	    bool ownLength = true);
	void forEachRepeatedManager(
	    ModelStackWithTimelineCounter* thisModelStack, ModelStackWithTimelineCounter* otherModelStack, int32_t offset,
	    deluge::base::function_ref<void(ParamManagerForTimeline&, ParamManagerForTimeline&, const RepeatArgs&)> visit);
	void instrumentBeenEdited() override;
	/// @brief Change this clip to a MIDI or CV Instrument. A Synth or Kit is acquired by InstrumentLoad: see
	///        beginChangeOutputType() and applyChangeOutputType(); this returns nullptr for one.
	/// @param modelStack   This clip's model stack.
	/// @param newOutputType The Instrument type to change to.
	/// @param from_song_view Whether the gesture was made in the song view, where the whole Instrument is replaced.
	/// @param opening The step the swap records into (a browser visit's); null for a track step of its own
	///                (edits::kTrackStep).
	/// @return The new Instrument, or nullptr when @p newOutputType is unchanged or is a Synth or Kit.
	Instrument* changeOutputType(ModelStackWithTimelineCounter* modelStack, OutputType newOutputType,
	                             bool from_song_view, const deluge::edits::StepOpening* opening = nullptr);
	/// @brief A Synth or Kit change-type's card-free prologue: which preset to walk for, from where.
	/// @param modelStack   This clip's model stack.
	/// @param newOutputType The Synth or Kit type to change to.
	/// @param from_song_view Whether the gesture was made in the song view.
	/// @param walk Filled with a Confirm walk from the type's backed-up preset.
	/// @return false when the clip already has @p newOutputType.
	bool beginChangeOutputType(ModelStackWithTimelineCounter* modelStack, OutputType newOutputType, bool from_song_view,
	                           deluge::storage::AcquireWalkSpec* walk);
	/// @brief Swap in the Synth or Kit a change-type acquired.
	/// @param modelStack   This clip's model stack.
	/// @param newOutputType The Synth or Kit type being applied.
	/// @param from_song_view Whether the gesture was made in the song view.
	/// @param acquired The result of resolving beginChangeOutputType()'s walk.
	/// @return The new Instrument, or nullptr when the acquisition failed (its error shown).
	Instrument* applyChangeOutputType(ModelStackWithTimelineCounter* modelStack, OutputType newOutputType,
	                                  bool from_song_view, const deluge::storage::AcquireResult& acquired);
	/// @brief The swap every change-type ends with, one undo step: the whole Instrument replaced
	///        (edits::replace_track), or this clip moved to @p newInstrument's track (edits::move_clip_to_output). With
	///        a kit on either side the clip is swapped for a copy in its place: what follows is the copy's, and a
	///        holder of this clip follows it by place (edits::place_of).
	/// @param modelStack   This clip's model stack.
	/// @param newOutputType The Instrument type being switched to.
	/// @param newInstrument The Instrument to switch to.
	/// @param instrumentAlreadyInSong Whether @p newInstrument is already in the song's output list.
	/// @param canReplaceWholeInstrument Whether the old Instrument may be replaced outright rather than just this
	///        clip's Instrument pointer changed.
	/// @param opening The step the swap records into.
	/// @return The new Instrument; nullptr when the swap failed (its error shown).
	Instrument* finishChangeOutputType(ModelStackWithTimelineCounter* modelStack, OutputType newOutputType,
	                                   Instrument* newInstrument, bool instrumentAlreadyInSong,
	                                   bool canReplaceWholeInstrument, const deluge::edits::StepOpening& opening);
	Error transferVoicesToOriginalClipFromThisClone(ModelStackWithTimelineCounter* modelStackOriginal,
	                                                ModelStackWithTimelineCounter* modelStackClone) override;
	void getSuggestedParamManager(Clip* newClip, ParamManagerForTimeline** suggestedParamManager,
	                              Sound* sound) override;
	ParamManagerForTimeline* getCurrentParamManager() override;

	/// @brief [load] Drops each row's drum link the file named and the load has not resolved.
	void discard_loaded_row_links();
	Error claimOutput(ModelStackWithTimelineCounter* modelStack) override;
	char const* getXMLTag() override { return "instrumentClip"; }
	void finishLinearRecording(ModelStackWithTimelineCounter* modelStack, Clip* nextPendingLoop,
	                           int32_t buttonLatencyForTempolessRecord) override;
	Error beginLinearRecording(ModelStackWithTimelineCounter* modelStack, int32_t buttonPressLatency) override;
	Clip* cloneAsNewOverdub(ModelStackWithTimelineCounter* modelStack, OverDubType newOverdubNature) override;
	bool isAbandonedOverdub() override;
	void quantizeLengthForArrangementRecording(ModelStackWithTimelineCounter* modelStack, int32_t lengthSoFar,
	                                           uint32_t timeRemainder, int32_t suggestedLength,
	                                           int32_t alternativeLongerLength) override;
	void setupAsNewKitClipIfNecessary(ModelStackWithTimelineCounter* modelStack);
	bool getCurrentlyRecordingLinearly() override;
	void abortRecording() override;
	void yDisplayNoLongerAuditioning(int32_t yDisplay, Song* song);
	void shiftOnlyOneNoteRowHorizontally(ModelStackWithNoteRow* modelStack, int32_t shiftAmount,
	                                     bool shiftSequenceAndMPE);
	int32_t getMaxLength() override;
	bool hasAnyPitchExpressionAutomationOnNoteRows();
	ModelStackWithNoteRow* duplicateModelStackForClipBeingRecordedFrom(ModelStackWithNoteRow* modelStack,
	                                                                   char* otherModelStackMemory);
	void incrementPos(ModelStackWithTimelineCounter* modelStack, int32_t numTicks) override;

	// ----- TimelineCounter implementation -------
	[[nodiscard]] ActiveModOwner getActiveModOwner(bool song_or_arranger_root) override;

protected:
	void posReachedEnd(ModelStackWithTimelineCounter* modelStack) override;
	bool wantsToBeginLinearRecording(Song* song) override;
	bool cloneOutput(ModelStackWithTimelineCounter* modelStack) override;
	void pingpongOccurred(ModelStackWithTimelineCounter* modelStack) override;

private:
	InstrumentClip* instrumentWasLoadedByReferenceFromClip{};
	/// The song's clip mode records, which hold this clip's by its id (bound at construction).
	deluge::project::ClipModes* clipModes_{nullptr};
	/// The clip's play state: a clone's starts where its source's stands (ClipPlayer::copy_rows_from()).
	deluge::players::ClipPlayer player_{*this};

	void deleteEmptyNoteRowsAtEitherEnd(bool onlyIfNoDrum, ModelStackWithTimelineCounter* modelStack,
	                                    bool mustKeepLastOne = true, bool keepOnesWithMIDIInput = true);
	Error undoUnassignmentOfAllNoteRowsFromDrums(ModelStackWithTimelineCounter* modelStack);
	bool possiblyDeleteEmptyNoteRow(NoteRow* noteRow, bool onlyIfNoDrum, Song* song, bool onlyIfNonNumeric = false,
	                                bool keepIfHasMIDIInput = true);
	void actuallyDeleteEmptyNoteRow(ModelStackWithNoteRow* modelStack);
	void prepareToEnterKitMode(Song* song);
	Error readMIDIParamsFromFile(Deserializer& reader, int32_t readAutomationUpToPos);

	/// @brief Create a fresh DocNoteRow in this clip's DocClip.note_rows pool, seed it from the engine row's current
	///        scalar fields, and bind the row to it.
	///
	/// No-op if the clip isn't DOM-bound. Called at every note-row create/clone/load site.
	/// @param nr The engine note row to bind.
	// The row Edits add and remove a clip's rows with their records, as its own create and delete do
	friend class deluge::edits::AddNoteRow;
	friend class deluge::edits::RemoveNoteRow;
	/// @brief Bind @p nr to a new record, under @p given's id or a new one; the row is noted as absent first, so an
	/// open
	///        capture frame holds that it was made.
	void bindNoteRowStructure(NoteRow& nr, std::optional<deluge::project::NoteRowId> given = std::nullopt);
	/// @brief [interaction] or [storage] @p row, just bound, of a list the render walks: its player is made now, the
	///        render held (ClipPlayer::claim()), so the render plays it with its state from its first step.
	void claim_walked_row(const NoteRow& row);
	/// @brief [interaction] Room for @p rows rows of this clip in its own player and in its instrument's active sets,
	///        made before a row can be bound (the render binds only into room made off it). Nothing on the render.
	void reserveRowRoom(int32_t rows);
	/// @brief [interaction] A new engine row at @p index, room made for it first (reserveRowRoom()).
	/// @return The row, or nullptr where there was no memory for it.
	NoteRow* insertRowWithRoom(int32_t index);
	/// @brief Gives a new @p row (bound, so its id is minted) its colour: `project::colour_offset_for` under
	///        @p song's colour seed, keyed by its pitch in this clip, or by its row id in a kit. Not for a row a load,
	///        a clone or an undo brings back with its own colour.
	void colour_new_row(NoteRow& row, const Song& song);
	/// @brief Bind @p nr to a copy of the record it had (its id and link kept): a row put back by an undo.
	void bind_note_row_record(NoteRow& nr, const deluge::project::DocNoteRow& record);
	/// @brief Erase a removed engine row's DocNoteRow from the DocClip pool and clear its back-pointer; the row takes
	///        its notes back first.
	/// @param nr The engine note row being removed.
	/// @return The erased record, holding no notes, or none when the row had none.
	std::optional<deluge::project::DocNoteRow> unbindNoteRowStructure(NoteRow& nr);

	bool currentlyRecordingLinearly;
};
