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
#include "io/midi/learned_midi.h"
#include "memory/heaps.h"
#include "model/clip/clip_view.h"
#include "model/timeline_counter.h"
#include "modulation/params/param_manager.h"
#include "project/doc_clip.h"
#include "project/owner_plugin.h"
#include "project/topology/topology.h"
#include "util/render_model_writes.h"

import std.compat;
import deluge.serialization.value;

class Song;
class ParamManagerForTimeline;
class Output;
class AudioClip;
class InstrumentClip;
class Action;
class ParamManagerForTimeline;
class ModelStackWithTimelineCounter;
class Serializer;
class Deserializer;

namespace deluge::project {
class Song;
} // namespace deluge::project

class Clip : public TimelineCounter {

public:
	Clip(ClipType newType, Song& song, uint32_t loadedId = 0);
	~Clip() override;

	/// @brief How many Clips have been destroyed while something the render reads between blocks still pointed at
	///        them, since boot.
	/// @note A reference counts when it is the current song's currentClip or syncScalingClip, another of its clips'
	///       beingRecordedFromClip, or the activeClip of an output in the current song. Each is checked in ~Clip's
	///       body, before anything is cleared.
	/// @return The running count.
	static int32_t clipsDestroyedWhileReferenced();
	bool cancelAnyArming();
	int32_t getMaxZoom();
	virtual int32_t getMaxLength();
	/// @brief A copy of this clip, put in @p modelStack as its timeline counter.
	/// @param clone_id The copy's id: an Edit's, already minted by the topology; 0 mints one.
	virtual Error clone(ModelStackWithTimelineCounter* modelStack, bool shouldFlattenReversing = false,
	                    uint32_t clone_id = 0) const = 0;
	void cloneFrom(Clip const* other);
	void beginInstance(Song* song, int32_t arrangementRecordPos);
	void endInstance(int32_t arrangementRecordPos, bool evenIfOtherClip = false);
	virtual void setPos(ModelStackWithTimelineCounter* modelStack, int32_t newPos,
	                    bool useActualPosForParamManagers = true);
	virtual void setPosForParamManagers(ModelStackWithTimelineCounter* modelStack, bool useActualPos = true);
	virtual void expectNoFurtherTicks(Song* song, bool actuallySoundChange = true) = 0;
	virtual void resumePlayback(ModelStackWithTimelineCounter* modelStack, bool mayMakeSound = true) = 0;
	virtual void reGetParameterAutomation(ModelStackWithTimelineCounter* modelStack);
	virtual void processCurrentPos(ModelStackWithTimelineCounter* modelStack, uint32_t ticksSinceLast);
	void prepareForDestruction(ModelStackWithTimelineCounter* modelStack,
	                           InstrumentRemoval instrumentRemovalInstruction);
	uint32_t getActualCurrentPosAsIfPlayingInForwardDirection();
	int32_t getCurrentPosAsIfPlayingInForwardDirection();
	Clip* getClipBeingRecordedFrom();
	Clip* getClipToRecordTo();
	[[nodiscard]] bool isArrangementOnlyClip() const;
	bool isActiveOnOutput();
	virtual bool deleteSoundsWhichWontSound(Song* song);
	/// @brief Append one repeat of the clip @p otherModelStack names to this take: its content and its length. Its
	///        automation is appended on the interaction tier (deluge::modulation::catchUpArrangementTakes()).
	virtual Error appendClip(ModelStackWithTimelineCounter* thisModelStack,
	                         ModelStackWithTimelineCounter* otherModelStack);
	/// @brief The arguments with which a repeat of @p otherClip at @p offset is appended to a clip's params.
	static RepeatArgs repeatArgs(const Clip& otherClip, int32_t offset);
	Error resumeOriginalClipFromThisClone(ModelStackWithTimelineCounter* modelStackOriginal,
	                                      ModelStackWithTimelineCounter* modelStackClone);
	virtual Error transferVoicesToOriginalClipFromThisClone(ModelStackWithTimelineCounter* modelStackOriginal,
	                                                        ModelStackWithTimelineCounter* modelStackClone) {
		return Error::NONE;
	}
	virtual void increaseLengthWithRepeats(ModelStackWithTimelineCounter* modelStack, int32_t newLength,
	                                       IndependentNoteRowLengthIncrease independentNoteRowInstruction,
	                                       bool completelyRenderOutIterationDependence = false,
	                                       bool repeatLanes = true) {
	} // This is not implemented for AudioClips - because in the cases where we call this, we don't want it to happen
	  // for AudioClips
	virtual void lengthChanged(ModelStackWithTimelineCounter* modelStack, int32_t oldLength);
	virtual void getSuggestedParamManager(Clip* newClip, ParamManagerForTimeline** suggestedParamManager, Sound* sound);
	virtual ParamManagerForTimeline* getCurrentParamManager() { return nullptr; }

	// You're likely to want to call pickAnActiveClipIfPossible() after this
	virtual void detachFromOutput(ModelStackWithTimelineCounter* modelStack, bool shouldRememberDrumName,
	                              bool shouldDeleteEmptyNoteRowsAtEndOfList = false,
	                              bool shouldRetainLinksToSounds = false, bool keepNoteRowsWithMIDIInput = true,
	                              bool shouldGrabMidiCommands = false, bool shouldBackUpExpressionParamsToo = true) = 0;

	virtual Error undoDetachmentFromOutput(ModelStackWithTimelineCounter* modelStack);

	// To be called after Song loaded, to link to the relevant Output object
	virtual Error claimOutput(ModelStackWithTimelineCounter* modelStack) = 0;
	virtual void finishLinearRecording(ModelStackWithTimelineCounter* modelStack, Clip* nextPendingLoop = nullptr,
	                                   int32_t buttonLatencyForTempolessRecord = 0) = 0;
	virtual Error beginLinearRecording(ModelStackWithTimelineCounter* modelStack, int32_t buttonPressLatency) = 0;
	bool opportunityToBeginSessionLinearRecording(ModelStackWithTimelineCounter* modelStack, bool* newOutputCreated,
	                                              int32_t buttonPressLatency);
	virtual Clip* cloneAsNewOverdub(ModelStackWithTimelineCounter* modelStack, OverDubType newOverdubNature) = 0;

	/// returns whether the clip needs to be cloned for overdubs (old style) or will actually overdub its audio like a
	/// normal looper
	virtual bool shouldCloneForOverdubs() {
		return true; // instrument version of in place overdub doesn't quite work so never do it for now
	};
	void setupOverdubInPlace(OverDubType type);
	virtual bool getCurrentlyRecordingLinearly() = 0;
	virtual void clear(Action* action, ModelStackWithTimelineCounter* modelStack, bool clearAutomation,
	                   bool clearSequenceAndMPE);

	void writeToFile(Serializer& writer, Song* song);
	virtual void writeDataToFile(Serializer& writer, Song* song);
	void writeMidiCommandsToFile(Serializer& writer, Song* song);
	virtual char const* getXMLTag() = 0;
	virtual Error readFromFile(Deserializer& reader, Song* song) = 0;
	/// @brief Read this clip type's pure view-state from its Value node.
	///
	/// Called by Song::readClipsFromFile right after construction. The base reads the fields shared by both clip types.
	/// @param clipNode The clip's tree node.
	virtual void readShellFromTree(const deluge::serialization::Value& clipNode);

	virtual void copyBasicsFrom(Clip const* otherClip);
	void setupForRecordingAsAutoOverdub(Clip* existingClip, Song* song, OverDubType newOverdubNature);
	void outputChanged(ModelStackWithTimelineCounter* modelStack, Output* newOutput);
	virtual bool isAbandonedOverdub() = 0;
	virtual bool wantsToBeginLinearRecording(Song* song);
	virtual void quantizeLengthForArrangementRecording(ModelStackWithTimelineCounter* modelStack, int32_t lengthSoFar,
	                                                   uint32_t timeRemainder, int32_t suggestedLength,
	                                                   int32_t alternativeLongerLength) = 0;
	virtual void abortRecording() = 0;
	virtual void stopAllNotesPlaying(Song* song, bool actuallySoundChange = true) {}
	virtual bool willCloneOutputForOverdub() { return false; }
	void setSequenceDirectionMode(ModelStackWithTimelineCounter* modelStack, SequenceDirection newSequenceDirection);
	virtual void incrementPos(ModelStackWithTimelineCounter* modelStack, int32_t numTicks);
	/// @brief Shift the clip's notes (an audio clip's sample) by @p amount, wrapping at its length, and re-read its
	///        automation where it plays; its lanes are the caller's (edits::ShiftClip).
	/// @return Whether anything shifted.
	virtual bool shiftHorizontally(ModelStackWithTimelineCounter* modelStack, int32_t amount,
	                               bool shiftSequenceAndMPE) = 0;

	// ----- TimelineCounter implementation -------
	[[nodiscard]] uint32_t getLivePos() const override;
	[[nodiscard]] int32_t getLoopLength() const override;
	[[nodiscard]] bool isPlayingAutomationNow() const override;
	[[nodiscard]] bool backtrackingCouldLoopBackToEnd() const override;
	[[nodiscard]] int32_t getPosAtWhichPlaybackWillCut(ModelStackWithTimelineCounter const* modelStack) const override;
	[[nodiscard]] int32_t getLastProcessedPos() const override;
	bool possiblyCloneForArrangementRecording(ModelStackWithTimelineCounter* modelStack) override;
	TimelineCounter* getTimelineCounterToRecordTo() override;
	[[nodiscard]] ActiveModOwner getActiveModOwner(bool song_or_arranger_root) override;
	void expectEvent() override;

	/// @brief Notify observers that this clip's content changed.
	///
	/// Raises the clip's session index when it has one, or the coarse ClipContent bit otherwise
	/// (arrangement-only clips). [any]
	void notify_content_changed();

	Output* output;
	// Song::renderAudio() reads these three with output for every Output, every block: keep them in one cache line
	Clip* beingRecordedFromClip;
	bool soloingInSessionMode;
	bool activeIfNoSolo;

	/// Clip colour offset lives in the DOM DocClip (see loopLength()).
	[[nodiscard]] int16_t colourOffset() const { return fields().colour_offset; }
	void setColourOffset(int32_t newOffset) {
		if (fields_to_write().colour_offset != static_cast<int16_t>(newOffset)) {
			write_fields().colour_offset = static_cast<int16_t>(newOffset);
		}
	}

	const ClipType type;
	/// Clip section lives in the DOM DocClip (see loopLength()). 255 = arrangement-only.
	/// @return The clip's section: on the render tier, its view's (played_view()); elsewhere, the record's.
	[[nodiscard]] uint8_t section() const {
		return deluge::memory::onRenderTier() ? played_view_.section : fields().section;
	}
	void setSection(uint8_t newSection) {
		if (fields_to_write().section != newSection) {
			write_fields().section = newSection;
		}
		if (deluge::memory::onRenderTier()) {
			played_view_.section = newSection; // the render's own write: it plays what it wrote
			note_render_view_write(RenderViewWrite::Section);
		}
	}
	/// @brief This new clip made an arrangement-only one: in no section, and never playing by itself (an instance plays
	///        it).
	void make_arrangement_only() {
		setSection(255);
		activeIfNoSolo = false;
	}
	/// @brief [render] A clip the render just made, an arrangement take's: in no section and @p length long. Its record
	///        is the clip's own until the next commit hands it to the model, so no step notes the write (write_fields()
	///        would, on the interaction tier).
	void make_render_take(int32_t length);
	/// @brief Whether the clip launches or stops at the next launch point. Written through `setArmState`, which tells
	///        the UI: the arm flash runs while any clip is armed.
	ArmState armState;
	/// @brief Arm or disarm the clip; a change raises `Dirty::ClipArming`. [any]
	/// @param state The arm state from now on.
	void setArmState(ArmState state);
	bool activeIfNoSoloBeforeStemExport; // Used by stem export to restore previous state
	bool exportStem;                     // Used by stem export to flag if this note row should be exported
	bool wasActiveBefore;                // A temporary thing used by Song::doLaunch()
	bool gotInstanceYet{};               // For use only while loading song

	bool isPendingOverdub;
	bool isUnfinishedAutoOverdub;
	bool wasWantingToDoLinearRecordingBeforeCountIn{}; // Only valid during a count-in
	OverDubType overdubNature;
	/// The next overdub of a pending continuous-layering overdub, made and published on the interaction tier: the
	/// render takes it when this clip begins recording, and never clones on its own. Freed with the clip.
	std::atomic<Clip*> overdubSpare{nullptr};
	/// What the spare was staged (or failed to be) from: a key of the clip's lanes' publications, length, section,
	/// colour, launch style, soloing and output. 0: none was. A clip changed since needs a new spare.
	uint32_t overdubSpareAgainst = 0;

	LearnedMIDI muteMIDICommand;

	/// @brief Rename the clip: its record, which a save writes, and the name the UI shows.
	/// @param newName The new name; uniqueness within the track is the caller's to check.
	void setName(std::string_view newName) {
		name = newName;
		if (fields_to_write().name != name) {
			write_fields().name = name;
		}
	}
	/// @brief Set the clip's direction in its record and on the clip, leaving its play position as it is.
	/// @param mode The new direction.
	void setSequenceDirectionModeRaw(SequenceDirection mode) {
		sequenceDirectionMode = mode;
		if (fields_to_write().sequence_direction != mode) {
			write_fields().sequence_direction = mode;
		}
	}
	/// @brief The clip's own fields (its record's DocClipFields), to read.
	[[nodiscard]] const deluge::project::DocClipFields& fields() const {
		deluge::note_clip_fields_record_read();
		return docClip_->fields;
	}
	/// @brief The clip's own fields as a write reads them before it writes: on the render tier, a read its write makes
	///        on purpose (the render's writes of a clip's fields are W4's to move off it), probed.
	[[nodiscard]] const deluge::project::DocClipFields& fields_to_write() const;
	/// @brief The clip's own fields, to write: noted first into the open capture frame (project::Song::
	///        note_clip_fields), except on the render tier, whose writes (a take lengthening its clip) no step holds.
	[[nodiscard]] deluge::project::DocClipFields& write_fields();
	/// @brief Writes the clip's own fields by @p change (given a copy to change), through write_fields() only where it
	///        changes one: a write that changes nothing is noted nowhere.
	template <std::invocable<deluge::project::DocClipFields&> Change>
	void update_fields(Change&& change) {
		const deluge::project::DocClipFields& current = fields_to_write();
		deluge::project::DocClipFields changed = current;
		std::forward<Change>(change)(changed);
		if (!(changed == current)) {
			write_fields() = std::move(changed);
		}
	}
	/// @return The clip's loop length: on the render tier, the length its take reached there while the drain has not
	///         yet written it (extend_playback()), else its view's (played_view()); elsewhere, the record's.
	[[nodiscard]] int32_t loopLength() const {
		return deluge::memory::onRenderTier() ? played_loop_length() : fields().loop_length;
	}
	/// @return [render] The loop length the render plays: the length its take reached there while the drain has not
	///         yet written it (extend_playback()), else its view's (played_view()). For the render's own paths, which
	///         know their tier: loopLength() asks it at each call.
	[[nodiscard]] int32_t played_loop_length() const noexcept {
		const int32_t playing = playback_length();
		return playing != 0 ? playing : played_view_.loop_length;
	}
	/// @brief Sets the record's loop length; the render plays it from the take of the view carrying it, or at once
	///        where the render writes it (play_record_length()).
	void setLoopLength(int32_t newLength) {
		deluge::note_model_write(deluge::ModelWriteSite::CLIP_LENGTH);
		if (newLength != fields_to_write().loop_length) {
			timedMainKeysStale_ = true; // main's lanes were timed against the old length: forgotten at the next save
			write_fields().loop_length = newLength;
		}
		if (deluge::memory::onRenderTier()) {
			played_view_.loop_length = newLength; // the render's own write: it plays what it wrote
			note_render_view_write(RenderViewWrite::LoopLength);
		}
		play_record_length();
	}
	/// @brief [audio] The render's take reached its loop end and plays on to @p length: the render reads it from
	///        loopLength() until the drain writes it into the record (land_extend()) or the record's length changes.
	///        An extend reached after a length edit outlives the edit's take (play_record_length()).
	void extend_playback(int32_t length) {
		std::atomic_ref{edited_length_}.store(kNoEditedLength, std::memory_order_relaxed);
		std::atomic_ref{playback_length_}.store(length, std::memory_order_relaxed);
	}
	/// @return The length the render plays to past the record's (extend_playback()); 0 where it plays the record's.
	[[nodiscard]] int32_t playback_length() const {
		return std::atomic_ref{playback_length_}.load(std::memory_order_relaxed);
	}
	/// @brief [interaction] Writes @p length, an extend the render reached, into the record; the render plays on to it
	///        until it takes the view carrying it, once it has reached no further.
	void land_extend(int32_t length);
	/// @brief The record's loop length overrides an extend the drain has not written. On the render, at once; on the
	///        interaction tier, from the take of the view carrying the record's length (take_view()): until then the
	///        render plays on to its extend, not back to the view it holds.
	void play_record_length();
	/// @return [render] The clip's view as the render reads it: given before the render could reach the clip
	///         (model::give_view()), replaced by the take of each batch naming the clip (take_view()).
	[[nodiscard]] const deluge::model::ClipView& played_view() const noexcept { return played_view_; }
	/// @brief [render] The take's write of the view a batch carries, built when the render's own writes of the view
	///        stood at @p render_writes (render_view_writes()): a value the render wrote since keeps the render's.
	///        The render plays the record's loop length from here once the view holds it (play_record_length()).
	void take_view(const deluge::model::ClipView& view, uint32_t render_writes) noexcept;
	/// @brief model::give_view()'s write of the view, where the render cannot reach the clip, is held off, or is the
	///        caller.
	void set_played_view(const deluge::model::ClipView& view) noexcept { played_view_ = view; }
	/// @brief [interaction] model::give_view()'s write of the view off the render: counted (RenderViewWrite::Given), so
	///        the take of a batch staged before it keeps the view given.
	void set_given_view(const deluge::model::ClipView& view) noexcept;
	/// A value of the view the render writes itself (W4 moves those writes off it), and the whole view given off the
	/// render (model::give_view()), which a batch staged before it does not override.
	enum class RenderViewWrite : uint8_t { LoopLength, Section, LaunchStyle, Given };
	/// @return [render] [interaction] The render's writes of its view so far, a byte a value (RenderViewWrite): the
	///         batch a view rides in notes them as the view is built, and its take keeps what the render wrote since.
	[[nodiscard]] uint32_t render_view_writes() const noexcept {
		return std::atomic_ref{render_view_writes_}.load(std::memory_order_acquire);
	}
	/// @return [interaction] render_view_writes() as the last view staged for the clip found them.
	[[nodiscard]] uint32_t staged_render_view_writes() const noexcept { return staged_render_view_writes_; }
	/// @brief [interaction] Notes @p writes as the render's writes the view staged now was built after.
	void set_staged_render_view_writes(uint32_t writes) noexcept { staged_render_view_writes_ = writes; }
	/// @return [interaction] The newest view handed to the render: given (model::give_view()) or staged with a batch,
	///         taken or not. The interaction tier's own copy, which it compares with the records.
	[[nodiscard]] const deluge::model::ClipView& newest_view() const noexcept { return newest_view_; }
	/// @brief [interaction] Notes @p view as the newest handed to the render.
	void set_newest_view(const deluge::model::ClipView& view) noexcept { newest_view_ = view; }
	/// The name a clip's own param set's main keys are kept under in its record's extras (project/main_keys.h).
	static constexpr std::string_view kClipParamsKey = "paramsMainKeys";
	/// @brief Forgets the timed main keys kept on this clip's own param set (project/main_keys.h): its lanes no
	///        longer line up once its automation shifts. Not on the audio thread (it frees).
	void forgetTimedMainKeys();
	/// @brief Forgets them if the clip's length changed since they were read: a save does this before it writes the
	///        param set.
	void forgetStaleTimedMainKeys();
	/// @brief The kept main keys of the clip's own param set are the ones just read: no length change has outdated
	/// them.
	void mainKeysRead() { timedMainKeysStale_ = false; }
	/// @brief A clone takes @p other's kept main keys of its param set, and whether they are outdated.
	void copyMainKeysFrom(const Clip& other);
	/// Whether this clip's structure is bound to a tree record. Always true after construction.
	[[nodiscard]] bool isDomBound() const { return docClip_ != nullptr; }
	/// Clip structure lives in a DOM `DocClip` (`Song::clip_structure`), never an engine field. `docClip_` is bound in
	/// the Clip ctor under the clip's durable id and is authoritative for the clip's whole life (always non-null). It
	/// points into a std::map (clip_structure), so it is address-stable across other clips' inserts; `~Clip` removes
	/// the entry.
	deluge::project::DocClip* docClip_{nullptr};
	/// Whether the clip's length changed since its param set's main keys were read (forgetStaleTimedMainKeys).
	bool timedMainKeysStale_{false};
	/// The song's topology: where this clip's rows get their ids.
	deluge::project::Topology* topology_{nullptr};
	/// The song's model, holding this clip's records: its rows note their records to it before each write.
	const deluge::project::Song* model_{nullptr};

	// Before linear recording of this Clip began, and this Clip started getting extended to multiples of this
	int32_t originalLength;

	int32_t lastProcessedPos{};

	int32_t repeatCount{};

	uint32_t indexForSaving{}; // For use only while saving song

	/// Stable, persisted, per-song serial identity (the DOM reference foundation, distinct from the
	/// transient positional indexForSaving). Assigned in the ctor from the song's counter (or the loaded id);
	/// resolve via Song::clipForId.
	[[nodiscard]] uint32_t id() const { return id_; }

	/// Clip launch style lives in the DOM DocClip (see loopLength()).
	/// @return The clip's launch style: on the render tier, its view's (played_view()); elsewhere, the record's.
	[[nodiscard]] LaunchStyle launchStyle() const {
		return deluge::memory::onRenderTier() ? played_view_.launch_style : fields().launch_style;
	}
	void setLaunchStyle(LaunchStyle s) {
		if (fields_to_write().launch_style != s) {
			write_fields().launch_style = s;
		}
		if (deluge::memory::onRenderTier()) {
			played_view_.launch_style = s; // the render's own write: it plays what it wrote
			note_render_view_write(RenderViewWrite::LaunchStyle);
		}
	}
	int64_t fillEventAtTickCount;
	bool overdubsShouldCloneOutput{};

	// START ~ new Automation Clip View Variables
	bool onAutomationClipView; // new to save the view that you are currently in
	                           //(e.g. if you leave clip and want to come back where you left off)

	/// The param the automation view edits, by its owner's plugin and target; nullopt when none is.
	std::optional<deluge::project::PluginParam> selectedParam;
	int32_t lastSelectedParamShortcutX;
	int32_t lastSelectedParamShortcutY;
	int32_t lastSelectedParamArrayPosition;
	OutputType lastSelectedOutputType;
	PatchSource lastSelectedPatchSource;
	// END ~ new Automation Clip View Variables

	virtual bool isEmpty() = 0;

	// Setup the name per clip on session/song/grid view and to be selectable on the arranger
	std::string name{};

protected:
	virtual void posReachedEnd(ModelStackWithTimelineCounter* modelStack); // May change the TimelineCounter in the
	                                                                       // modelStack if new Clip got created
	virtual bool
	cloneOutput(ModelStackWithTimelineCounter* modelStack) = 0; // Returns whether a new Output was in fact created
	Error solicitParamManager(Song* song, ParamManager* newParamManager = nullptr,
	                          Clip* favourClipForCloningParamManager = nullptr);
	virtual void pingpongOccurred(ModelStackWithTimelineCounter* modelStack) {}

private:
	/// Stable per-song serial identity; see id(). Minted in the ctor.
	uint32_t id_{0};
	/// The render's own loop length while its take's extend waits for the drain (extend_playback()); 0 for the
	/// record's. Written by the render, cleared by the interaction tier: one aligned word, read whole.
	/// Both tiers read and write it: only through std::atomic_ref.
	alignas(std::atomic_ref<int32_t>::required_alignment) mutable int32_t playback_length_{0};
	/// The render's view of the clip: read and written on the render only, but for model::give_view().
	deluge::model::ClipView played_view_{};
	/// No length edited over an extend: see edited_length_.
	static constexpr int32_t kNoEditedLength = -1;
	/// The record's loop length the interaction tier wrote over the render's extend (play_record_length()): the take
	/// of a view holding it ends the extend. Both tiers: only through std::atomic_ref.
	alignas(std::atomic_ref<int32_t>::required_alignment) mutable int32_t edited_length_{kNoEditedLength};
	/// See render_view_writes(). Written by the render, read by both tiers: only through std::atomic_ref.
	alignas(std::atomic_ref<uint32_t>::required_alignment) mutable uint32_t render_view_writes_{0};
	/// See staged_render_view_writes(): the interaction tier's.
	uint32_t staged_render_view_writes_{0};
	/// @brief [render] Counts a write the render made of @p value in its view (render_view_writes()), and tells the
	///        interaction tier (model::render_view_writes_seen()) so its next batch carries the clip's view again.
	void note_render_view_write(RenderViewWrite value) noexcept;
	/// @brief Counts a write of @p value in render_view_writes(), its byte alone.
	void count_view_write(RenderViewWrite value) noexcept;
	/// The interaction tier's: see newest_view().
	deluge::model::ClipView newest_view_{};
};
