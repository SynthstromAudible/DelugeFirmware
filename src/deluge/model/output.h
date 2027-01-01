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

#include "processing/players/param_reads.h"
#include "processing/players/player_block.h"
#include "processing/players/sound_player.h"

#include "definitions_cxx.hpp"
#include "model/fx/reverb_candidate.h"
#include "model/sample/sample_recorder.h"
#include "model/topology/output_plays.h"
#include "model/topology/plays_unseeded.h"
#include "modulation/params/param_manager.h"
#include "project/controller_mapping.h"
#include "project/record_store.h"
#include "storage/audio/audio_load_context.h"
#include "storage/audio/sample_load_walk.h"
#include "util/container/ordered_pos_vector.h"
import std.compat;
import deluge.midi.device;
import deluge.dsp.core;

class InstrumentClip;
class Song;
class Clip;
class ParamManagerForTimeline;
class Kit;
class Sound;
using StereoSample = deluge::dsp::StereoSample;
class TimelineCounter;
class ModelStack;
class ModelStackWithTimelineCounter;
class ModelStackWithAutoParam;
class LearnedMIDI;
class ParamManager;
class Serializer;
class Deserializer;

namespace deluge::project {
struct DocOutput;
struct Song;
template <class T>
class RecordWriter;
} // namespace deluge::project

inline const char* outputTypeToString(OutputType type) {
	switch (type) {
	case OutputType::SYNTH:
		return "synth";
	case OutputType::KIT:
		return "kit";
	case OutputType::MIDI_OUT:
		return "MIDI";
	case OutputType::CV:
		return "CV";
	case OutputType::AUDIO:
		return "audio";
	default:
		return "none";
	}
}

/// @brief An arrangement instance as a song file holds it, until the song's load resolves its clip.
struct LoadedInstance {
	int32_t pos{0};    ///< Where it starts, in ticks.
	int32_t length{0}; ///< How long it plays, in ticks.
	uint32_t clip_code{
	    0}; ///< The clip's index in its list, bit 31 set for the arrangement-only list; all ones for none.
};

class Output {
public:
	Output(OutputType newType);
	virtual ~Output();
	/// @brief The params this track plays while it has no clip, or nullptr when it holds none. Its own: built from the
	/// model's (owner, none) lanes, or the set a clip left when it went.  [interaction] [audio]
	[[nodiscard]] ParamManagerForTimeline* clipless_params() {
		return clipless_params_.containsAnyMainParamCollections() ? &clipless_params_ : nullptr;
	}
	/// @brief The slot clipless_params() reads, empty or not: where a clipless set is put and taken from.
	[[nodiscard]] ParamManagerForTimeline& clipless_slot() { return clipless_params_; }
	/// Whether the clipless slot holds a view of a clip's parked lanes (main's first backup, played but not taken), not
	/// the owner's clipless set. Set by bridge::park_params when the owner is left with no clip and no clipless set;
	/// cleared by any write of the slot (hold_params, held_clip_gone, drop_held_params, a rebuild) and by a clip
	/// attaching (bridge::take_parked), which discards the view and takes the parked lanes.
	bool clipless_is_view_ = false;
	/// Sets held for clips by id where no model key can hold them yet (a file read before the owner had its id, an
	/// owner not adopted). Filled by bridge::hold_params with a clip; each clip's attach (bridge::take_parked) takes
	/// its own; a clip gone for good leaves its set as the clipless set (held_clip_gone); drop_held_params and
	/// drop_clip_keyed_params clear them.
	std::list<std::pair<uint32_t, ParamManagerForTimeline>> held_for_clips_;

	virtual bool matchesPreset(OutputType otherType, int32_t channel, int32_t channelSuffix, char const* otherName,
	                           char const* dirPath) = 0;

	/// [load] The instances read from the file, by position, until Song::readFromFile resolves their clips and puts
	/// them in the arrangement.
	deluge::OrderedPosVector<LoadedInstance> loaded_instances;
	[[nodiscard]] Clip* getActiveClip() const;
	std::string name{}; // Contains the display name as the user sees it.
	                    // E.g. on numeric Deluge, SYNT000 will be just "0". Definitely no leading zeros, so not "000".
	                    // On OLED Deluge I thiiink SYNT000 would be "SYNT000"?
	                    // Definitely does not contain the ".XML" on the end.
	Output* next;
	const OutputType type;
	bool mutedInArrangementMode;
	bool mutedInArrangementModeBeforeStemExport; // Used by stem export to restore previous state
	bool exportStem;                             // Used by stem export to flag if this output should be exported
	bool soloingInArrangementMode;
	bool inValidState;
	bool wasCreatedForAutoOverdub;
	bool armedForRecording;
	int16_t colour{0};

	uint8_t modKnobMode;

	/// @brief Stable, persisted, per-song serial identity (the basis for DOM references).
	///
	/// nullopt until restored on load or minted from the song's counter at load (assignMissingIds) or adoption; resolve
	/// via Song::outputForId.
	/// @return The output's id, or nullopt if unassigned.
	[[nodiscard]] std::optional<uint32_t> id() const { return id_; }
	/// @brief Gives this member its durable id. A first id makes it one of the members the topology counts, so it is
	///        given under exclusion from the render and noted as a topology change.
	/// @param id The id.
	void setId(uint32_t id);
	/// @brief Whose controls this output's own are (a synth's sound's, a kit's, an audio track's).
	/// @return The output's address, or nullopt before it has an id.
	[[nodiscard]] std::optional<deluge::project::ControlsAddress> ownControlsAddress() const {
		return id_ ? std::optional{deluge::project::ControlsAddress{deluge::project::ControlsAddress::Kind::OUTPUT,
		                                                            *id_}}
		           : std::nullopt;
	}

	/// @brief The output is its song's: its record is the one its song's model holds under its id. Song::adoptOutput
	/// binds it (and seeds the record via seedDocOutputIdentity()); an output of no song has no record.
	void bindModel(deluge::project::Song& model) noexcept { model_ = &model; }
	/// @brief The output is no song's.
	void unbindModel() noexcept { model_ = nullptr; }
	/// @return The model the output is bound to, or nullptr.
	[[nodiscard]] deluge::project::Song* model() const noexcept { return model_; }
	/// @return The output's record, to read, or nullptr when it has none. Valid until the record's next write: read
	/// it again after one.
	[[nodiscard]] const deluge::project::DocOutput* doc() const;
	/// @return The output's record, to write. Precondition: bound, with an id.
	[[nodiscard]] deluge::project::RecordWriter<deluge::project::DocOutput> writeDoc();
	/// @brief [audio], or [interaction] with the render held off: the render plays @p plays from here on, as the track
	///        table it takes publishes them (model::apply_plays).
	/// @param stamp The plays' stamp in the table (TrackEntry::plays_stamp), or 0 for plays no table stamped.
	void playFrom(const deluge::model::OutputPlays& plays, uint32_t stamp = 0) noexcept {
		played_ = plays;
		playedStamp_ = stamp;
#ifdef DELUGE_HOST
		playsSeeded_ = true;
#endif
	}
	/// @return [audio] What the render plays from this output: the plays the last table it took carried, or its seed.
	[[nodiscard]] const deluge::model::OutputPlays& played() const noexcept {
#ifdef DELUGE_HOST
		if (!playsSeeded_) {
			deluge::note_plays_unseeded();
		}
#endif
		return played_;
	}
	/// @return [audio] The stamp of the plays it last took (playFrom()): a table entry of that stamp holds them.
	[[nodiscard]] uint32_t playedStamp() const noexcept { return playedStamp_; }
	/// @brief [interaction] Seeds what the render plays from this output with its records' plays in @p song, the render
	///        held off: an output the render reaches before any table names it (Song::addOutput) plays its records.
	void seedPlayed(::Song& song);
	/// The Track Link flag a song file or a replaced instrument gave this output before it had a record, until
	/// Song::adoptOutput puts it there: the record alone holds the flag after that.
	bool trackLinkPending{false};

	/// @name "Record-authoritative identity"
	/// The 6 base Output identity scalars (name/colour/modKnobMode/mutedInArrangementMode/
	/// soloingInArrangementMode/armedForRecording) are DOM-authoritative at save. Every write funnels through these
	/// setters (write native cache + record; guarded, no FREEZE — Output may be momentarily unbound, a pre-bind write
	/// lands in the cache and the bind-time seed picks it up).
	/// @{
	void setName(std::string_view newName);
	void setColour(int16_t newColour);
	void setModKnobMode(uint8_t newMode);
	void setMutedInArrangement(bool v);
	void setSoloingInArrangement(bool v);
	void setArmedForRecording(bool v);
	/// @}

	/// @brief Reseed the record's 6 base identity fields from the current native values.
	///
	/// The load bridge, and the reseed helper for sites that can't call a single setter directly: the clone/replace
	/// families in song.cpp that bulk-copy fields between Outputs. Virtual so Instrument can also reseed its own tier
	/// (dir_path/default_velocity), and every polymorphic call site covers those fields too.
	virtual void seedDocOutputIdentity();

	/// @brief [interaction] At the bind: the record takes the settings the output held while it had none (its device
	///        and audio settings, which once bound live in the record alone). adoptOutput() calls it once, before
	///        seedDocOutputIdentity(); a reseed of a bound output leaves those settings to the record.
	virtual void recordUnboundSettings() {}

	/// @brief Re-reads each copy the output keeps of its record (the reverse of seedDocOutputIdentity()), once an undo
	/// or redo has put another version of the record in place. Writes nothing to the record.
	/// @param song The song that holds the output.
	virtual void projectRecord(Song& song);

	// Temp stuff for doLaunch()
	bool alreadyGotItsNewClip{};
	bool isGettingSoloingClip{};

	bool nextClipFoundShouldGetArmed{}; // Temp thing for Session::armClipsToStartOrSoloWithQuantization

	// reverbAmountAdjust has "1" as 67108864
	// Only gets called if there's an activeClip
	virtual void renderOutput(ModelStack* modelStack, std::span<StereoSample> outputBuffer,
	                          deluge::dsp::Q<31>* reverbBuffer, int32_t reverbAmountAdjust, int32_t sideChainHitPending,
	                          bool shouldLimitDelayFeedback, bool isClipActive) = 0;

	virtual void setupWithoutActiveClip(ModelStack* modelStack);
	virtual bool setActiveClip(
	    ModelStackWithTimelineCounter* modelStack,
	    PgmChangeSend maySendMIDIPGMs = PgmChangeSend::ONCE); // Will have no effect if it already had that Clip
	void pickAnActiveClipForArrangementPos(ModelStack* modelStack, int32_t arrangementPos,
	                                       PgmChangeSend maySendMIDIPGMs);
	void pickAnActiveClipIfPossible(ModelStack* modelStack, bool searchSessionClipsIfNeeded = true,
	                                PgmChangeSend maySendMIDIPGMs = PgmChangeSend::ONCE,
	                                bool setupWithoutActiveClipIfNeeded = true);
	void detachActiveClip(Song* currentSong);

	virtual bool isSkippingRendering() { return true; } // Not valid for Kits
	/// @return Whether an arrangement instance of this output in @p song plays @p clip.
	bool clipHasInstance(const Song& song, Clip* clip);
	/// @brief Erases every arrangement instance of @p clip in @p song.
	void deleteAnyInstancesOfClip(Song& song, Clip* clip);
	bool isEmpty();
	/// @brief @p clip's length changed from @p oldLength: each of its instances that played it once plays it once
	/// still.
	void clipLengthChanged(Song& song, Clip* clip, int32_t oldLength);
	virtual void cutAllSound() {}
	/// @brief The reverb's auto duck's search past this output: the loudest unautomated send among its active clip's
	/// owners, if louder than @p best, and how it ducks the return. An output with no audio sends nothing.
	/// @param best The best so far.
	/// @return The new best.
	[[nodiscard]] virtual deluge::model::ReverbCandidate reverbCandidate(deluge::model::ReverbCandidate best) {
		return best;
	}
	/// If there's a clip matching the name on this output, returns it.
	Clip* getClipFromName(std::string_view name);

	virtual int32_t doTickForwardForArp(ModelStack* modelStack, int32_t currentPos) { return 2147483647; }
	/// @brief [audio] [interaction] Ends the arrangement take recording on this output at @p actualEndPos: the take
	///        stops here, and its length is quantized and its instance ended there by land_arrangement_end(), at once
	///        off the render, at the drain on it (the render writes no record).
	void endAnyArrangementRecording(Song* song, int32_t actualEndPos, uint32_t timeRemainder);
	/// @brief [render] endAnyArrangementRecording() as the arrangement's tick runs it: the end is noted for the drain,
	///        which lands it; nothing of the landing is in the render's calls.
	void endAnyArrangementRecordingRendered(Song* song, int32_t actualEndPos, uint32_t timeRemainder);
	/// @brief [interaction] The arrangement take of @p take, ended at @p end_pos (and @p time_remainder past its tick):
	///        its length quantized to the arranger's zoom, held off the next instance, and its open instance ended
	///        there, with no undo (the take's step records its instance's final length).
	void land_arrangement_end(Song& song, Clip& take, int32_t end_pos, uint32_t time_remainder);
	virtual bool wantsToBeginArrangementRecording() { return armedForRecording; }

	// FIXME:I think that supplying clip here is only a hangover from old pre-2.0 files...
	virtual Error readFromFile(Deserializer& reader, Song* song, Clip* clip, int32_t readAutomationUpToPos);

	virtual bool readTagFromFile(Deserializer& reader, char const* tagName);
	void writeToFile(Clip* clipForSavingOutputOnly, Song* song);
	virtual bool writeDataToFile(Serializer& writer, Clip* clipForSavingOutputOnly,
	                             Song* song); // Returns true if it's ended the opening tag and gone into the sub-tags

	/// @brief Load every audio file this output's sounds name, on this tier, before returning.
	/// @param mayActuallyReadFiles false confines the load to files already in memory.
	/// @param context              The load this belongs to, or null: a kit or synth then also looks in its own
	///                             folder, when reading.
	void loadAllAudioFiles(bool mayActuallyReadFiles, deluge::storage::AudioLoadContext* context = nullptr);
	/// @brief Report every audio file this output's sounds name to @p visitor, in load order. Loads nothing.
	virtual deluge::storage::Walk walkSampleDemands(deluge::storage::SampleLoadVisitor& visitor) {
		return deluge::storage::Walk::Continue;
	}
	/// @brief As walkSampleDemands(), but only what this output's active clip needs to sound. Caller must check that
	///        there is an activeClip.
	virtual deluge::storage::Walk walkCrucialSampleDemands(deluge::storage::SampleLoadVisitor& visitor) {
		return deluge::storage::Walk::Continue;
	}

	// No activeClip needed. Call anytime the Instrument comes into existence on the main list thing
	virtual void resyncLFOs(bool reset_state = false) {};

	virtual void sendMIDIPGM() {};
	virtual void deleteBackedUpParamManagers(Song* song) {}
	virtual void prepareForHibernationOrDeletion() {}

	virtual char const* getXMLTag() = 0;
	virtual ParamManager* getParamManager(Song* song);

	virtual char const* getNameXMLTag() { return "name"; }

	virtual void offerReceivedNote(ModelStackWithTimelineCounter* modelStackWithTimelineCounter,
	                               deluge::midi::GroupRef from, bool on, int32_t channel, int32_t note,
	                               int32_t velocity, bool shouldRecordNotes, bool* doingMidiThru) {}
	virtual void offerReceivedPitchBend(ModelStackWithTimelineCounter* modelStackWithTimelineCounter,
	                                    deluge::midi::GroupRef from, uint8_t channel, uint8_t data1, uint8_t data2,
	                                    bool* doingMidiThru) {}
	virtual void offerReceivedCC(ModelStackWithTimelineCounter* modelStackWithTimelineCounter,
	                             deluge::midi::GroupRef from, uint8_t channel, uint8_t ccNumber, uint8_t value,
	                             bool* doingMidiThru) {}
	virtual void offerReceivedAftertouch(ModelStackWithTimelineCounter* modelStackWithTimelineCounter,
	                                     deluge::midi::GroupRef from, int32_t channel, int32_t value, int32_t noteCode,
	                                     bool* doingMidiThru) {}

	virtual void stopAnyAuditioning(ModelStack* modelStack) {}
	virtual void offerBendRangeUpdate(ModelStack* modelStack, deluge::midi::GroupRef from, int32_t channelOrZone,
	                                  int32_t whichBendRange, int32_t bendSemitones) {}

	// Arrangement stuff
	Error possiblyBeginArrangementRecording(Song* song, int32_t newPos);
	/// @brief [render] possiblyBeginArrangementRecording() as the render runs it (a count-in's end): the take's copy
	///        is the one the last job armed, and its clip waits for the next commit; the render never frees the clip.
	Error possiblyBeginArrangementRecordingRendered(Song* song, int32_t newPos);
	void endArrangementPlayback(Song* song, int32_t actualEndPos, uint32_t timeRemainder);
	/// @brief [render] endArrangementPlayback() as the render's stop runs it: a take ends by
	///        endAnyArrangementRecordingRendered().
	void endArrangementPlaybackRendered(Song* song, int32_t actualEndPos, uint32_t timeRemainder);
	bool recordingInArrangement;

	virtual bool needsEarlyPlayback() const { return false; }
	bool hasRecorder() { return recorder; }
	/// @return [audio] [interaction] Whether the song renders this output itself: no audio track monitors it. On the
	///         render as the take published it (the records' rule, OutputPlays::monitored), else the engine's claim.
	bool shouldRenderInSong() const;

	/// disable rendering to the song buffer if this clip is the input to an audio output that's monitoring
	void setRenderingToAudioOutput(bool monitoring, Output* output) {
		recorderIsEchoing = monitoring;
		outputRecordingThisOutput = output;
	}
	bool addRecorder(SampleRecorder* newRecorder) {
		if (recorder) {
			return false;
		}
		recorder = newRecorder;
		return true;
	}
	// returns whether a recorder was removed
	bool removeRecorder() {
		if (recorder) {
			recorder->removeFromOutput();
			recorder = nullptr;
			return true;
		}
		return false;
	}
	Output* getOutputRecordingThis() { return outputRecordingThisOutput; }
	// only for audio outputs, will be used for instruments when I implement routing notes between clips
	virtual void clearRecordingFrom() {}
	/// Which output this one records from, or nullptr. Only audio outputs ever record from another output.
	virtual Output* getOutputRecordingFrom() { return nullptr; }

protected:
	virtual Clip* createNewClipForArrangementRecording(ModelStack* modelStack) = 0;
	bool recorderIsEchoing{false};
	// for clearing pointers when this output is deleted
	Output* outputRecordingThisOutput{nullptr};
	Clip* activeClip{nullptr};
	SampleRecorder* recorder{nullptr};

private:
	/// The body of possiblyBeginArrangementRecording(): @p kRendered for the render's form.
	template <bool kRendered>
	Error beginArrangementRecordingOn(Song* song, int32_t newPos);
	template <bool kRendered>
	void endArrangementPlaybackOn(Song* song, int32_t actualEndPos, uint32_t timeRemainder);
	/// What both forms of endAnyArrangementRecording() do first: the take stops here.
	/// @return The take's clip, to land or note; null when there is nothing of the take's to land.
	Clip* stopArrangementTake(Song* song);
	/// Stable per-song serial identity; see id(). nullopt = standalone (not a song member) / unassigned.
	std::optional<uint32_t> id_{};
	deluge::project::Song* model_{nullptr};
	deluge::model::OutputPlays played_{}; ///< [audio] What the render plays: see played()
	uint32_t playedStamp_{0};             ///< [audio] played_'s stamp: see playedStamp()
#ifdef DELUGE_HOST
	bool playsSeeded_{false}; ///< Whether played_ was ever set: a render read before is counted
#endif
	ParamManagerForTimeline clipless_params_; ///< see clipless_params()

public:
	/// @brief What this output's own chain plays (a kit's FX and arp, an audio track's), or nullptr for an output
	///        whose chain is its sound's (a synth) or that has none (MIDI, CV).
	[[nodiscard]] virtual const deluge::players::TrackPlayer* trackPlayer() const { return nullptr; }
	/// @brief What this track's chain plays from: on the render, its player when it plays @p manager's sets; else
	///        @p manager's reads, whose values are the player's where one plays the sets.
	[[nodiscard]] const deluge::players::ParamReads& track_reads(const deluge::players::ManagerReads& manager) const {
		const deluge::players::TrackPlayer* player = trackPlayer();
		if (deluge::players::onRenderTier() && player != nullptr && player->plays(manager.manager())) {
			return *player;
		}
		deluge::players::noteManagerRead(deluge::players::ManagerReadSite::TrackFallback);
		return manager;
	}
	/// @brief [render], or [interaction] with the render held off. The switch routine: bind the players to the sets
	///        this output now plays (its active clip's, a row's, else its clipless set), derive every value there (an
	///        automated lane seeks to where the clip stands, any other takes its base; overrides cleared), then the
	///        switch work from the players (patching, the reverb).
	virtual void bindPlayer() {}
	/// @brief [render] The players @p clip's own sets play from now, each null where it plays another clip.
	[[nodiscard]] virtual deluge::players::OwnerPlayers playersFor(Clip& clip) { return {}; }
};
