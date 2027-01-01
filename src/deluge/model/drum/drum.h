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
#include "model/instrument/audition_holds.h"
#include "model/topology/drum_plays.h"
#include "model/topology/plays_unseeded.h"
#include "model/voiced.h"
#include "modulation/arpeggiator.h"
#include "project/record_store.h"
#include "project/topology/ids.h"
#include "storage/audio/sample_load_walk.h"
#include "storage/deserializer.h"
#include "storage/storage_manager.h"
import std.compat;

class Clip;
class Kit;
class ModelStackWithSoundFlags;
class ModelStackWithThreeMainThings;
class ModelStackWithTimelineCounter;
class ParamManager;
class ParamManagerForTimeline;
class Song;

namespace deluge::project {
struct DocDrum;
struct DrumIdentity;
struct Song;
template <class T>
class RecordWriter;
} // namespace deluge::project

/*
 * Kits are made up of multiple Drums. Even when they are not drum sounds, the class is called Drum, for better or
 * worse. In most instructional material for users, Synthstrom has referred to them often as “items within kits”, or
 * sometimes “rows” or “sounds” where applicable.
 *
 * Types of Drum are MIDIDrum, GateDrum, and SoundDrum (most often a sample).
 */

class Drum : public virtual Voiced {
public:
	Drum(DrumType newType);
	/// @brief Ends any audition hold of this drum, so no hold outlives it.
	~Drum() override { deluge::model::live_note::audition_forget(*this); }

	Kit* kit;

	/// @brief Set the drum's name; the single write funnel for it.
	///
	/// Writes the authoritative `DrumIdentity::name`. A drum not yet bound (a synth preset read into a kit row, before
	/// the song adopts it) holds the name itself, and its record takes it at adoption (take_unbound_name).
	/// @note Overloads mirror the call-site argument shapes: string literals / `.c_str()` (const char*),
	///       `std::string_view` (rename UI), and `std::string` rvalues (move-preserving). Bodies live in drum.cpp so
	///       they see the complete DocDrum type without pulling the doc header into this header.
	/// @param newName The new drum name.
	void setName(const char* newName);
	/// @copydoc setName(const char*)
	void setName(std::string_view newName);
	/// @copydoc setName(const char*)
	void setName(std::string&& newName);

	/// @brief The drum's name, read from the authoritative DocDrum record.
	///
	/// Returns a reference into stable DocDrum storage; callers that need a stable pointer/view
	/// (SoundDrum::getName const char*, RenameDrumUI string_view) rely on this. Body lives in drum.cpp for the
	/// complete DocDrum type. A drum not yet bound reads the name it holds (see setName), a reference that adoption
	/// empties: hold it no longer than that.
	/// @return The drum's name.
	[[nodiscard]] const std::string& name() const;
	/// @brief Hands the name this drum held while unbound to its just-bound record, unless the record has one.
	void take_unbound_name();

	const DrumType type;
	bool noteRowAssignedTemp{};
	uint8_t earlyNoteVelocity; // If 0, then there's none
	bool earlyNoteStillActive;

	bool auditioned;
	uint8_t lastMIDIChannelAuditioned; // Primarily for MPE purposes

	int8_t lastExpressionInputsReceived[2][kNumExpressionDimensions]{};

	/// Where InstrumentClip::getNoteRowForDrum last found this drum's row (main #5385). Only a hint, checked before
	/// use, so it can be stale or from another clip. The render and the UI both look rows up, so it is read and written
	/// through a relaxed std::atomic_ref.
	alignas(std::atomic_ref<int16_t>::required_alignment) int16_t noteRowIndexHint{-1};
	/// Where ClipPlayer::row_player_of() last found this drum's row player: a hint, checked before use, so it can be
	/// stale or from another clip. The render and the UI both look players up, so it goes through a relaxed
	/// std::atomic_ref.
	alignas(std::atomic_ref<uint16_t>::required_alignment) uint16_t rowPlayerHint{0};

	std::optional<uint32_t> id_;            // Stable per-song identity; see id(). nullopt = standalone / unassigned.
	deluge::project::Song* model_{nullptr}; // the song model the drum is bound to; see bindModel()

	LearnedMIDI midiInput;
	LearnedMIDI muteMIDICommand;

	ArpeggiatorForDrum arpeggiator;
	ArpeggiatorSettings arpSettings;

	virtual void noteOn(ModelStackWithThreeMainThings* modelStack, uint8_t velocity, int16_t const* mpeValues,
	                    int32_t fromMIDIChannel = MIDI_CHANNEL_NONE, uint32_t sampleSyncLength = 0,
	                    int32_t ticksLate = 0, uint32_t samplesLate = 0) = 0;
	virtual void noteOff(ModelStackWithThreeMainThings* modelStack, int32_t velocity = kDefaultLiftValue) = 0;

	/// @brief Report every audio file this drum's sound names to @p visitor, in load order. Loads nothing.
	/// @param visitor Receives each demand.
	/// @return Walk::Continue, or Walk::Stop if @p visitor asked to stop early.
	virtual deluge::storage::Walk walkSampleDemands(deluge::storage::SampleLoadVisitor& visitor) {
		return deluge::storage::Walk::Continue;
	}
	virtual void prepareDrumToHaveNoActiveClip() {}

	/// @brief Write this row's element.
	/// @param writer       Destination.
	/// @param savingSong   Whether it is written as part of a song (its id and MIDI commands with it).
	/// @param paramManager The params to write, or nullptr for none.
	/// @param song         The song the kit is saved with or from, whose table holds the row's bindings, or nullptr.
	virtual void writeToFile(Serializer& writer, bool savingSong, ParamManager* paramManager, Song* song) = 0;
	virtual Error readFromFile(Deserializer& reader, Song* song, Clip* clip, int32_t readAutomationUpToPos) = 0;
	virtual void drumWontBeRenderedForAWhile();
	virtual std::string getDrumName() = 0;
	virtual void choke(ModelStackWithSoundFlags* modelStack) {} // modelStack can be NULL if you really insist

	/// @brief Write this row's input and mute command as @p song's table holds them. A row @p song does not hold (a kit
	/// loaded outside it) has no table, so it writes its own commands.
	/// @param writer Destination.
	/// @param song   The song being saved, or nullptr.
	void writeMIDICommandsToFile(Serializer& writer, Song* song);
	void writeDrumTagsToFile(Serializer& writer, bool savingSong);
	bool readDrumTagFromFile(Deserializer& reader, char const* tagName);

	// --- Stable per-song serial identity (see Clip/Output::id). Assigned lazily on first song-save from
	// Song::generateNewDrumId, restored on load, and used to address this drum's automation lane in the
	// persistent tree (OwnerId::Drum) independent of its transient linked-list position. nullopt = unassigned. ---
	[[nodiscard]] std::optional<uint32_t> id() const { return id_; }
	/// @brief The kit lane this drum plays, by its id; nullopt for a drum not yet given one.
	[[nodiscard]] std::optional<deluge::project::KitRowId> lane() const {
		return id_ ? std::optional{deluge::project::KitRowId{*id_}} : std::nullopt;
	}
	/// @brief Gives this member its durable id. A first id makes it one of the members the topology counts, so it is
	///        given under exclusion from the render and noted as a topology change.
	/// @param id The id.
	void setId(uint32_t id);

	/// @brief The drum is its song's: its record is the one its song's model holds under its id. Song::adoptDrum binds
	/// it; a drum of no song, or of none yet, has no record.
	void bindModel(deluge::project::Song& model) noexcept { model_ = &model; }
	/// @brief The drum is no song's.
	void unbindModel() noexcept { model_ = nullptr; }
	/// @return The model the drum is bound to, or nullptr.
	[[nodiscard]] deluge::project::Song* model() const noexcept { return model_; }
	/// @return The drum's record, to read, or nullptr when it has none. Valid until the record's next write: read it
	/// again after one.
	[[nodiscard]] const deluge::project::DocDrum* doc() const;
	/// @return The drum's record, to write. Precondition: bound, with an id.
	[[nodiscard]] deluge::project::RecordWriter<deluge::project::DocDrum> writeDoc();
	/// @brief [audio], or [interaction] with the render held off: the render plays @p plays from here on, as the track
	///        table it takes publishes them (model::apply_plays). The arp, the render's working object, takes the
	///        plays' settings where they differ, and restarts when its preset, octave mode, note mode or chord type
	///        changed; it takes what the record holds of what it generated when that changed since the last plays,
	///        and otherwise keeps what it generates.
	/// @param stamp The plays' stamp in the table (TrackEntry::row_stamps), or 0 for plays no table stamped.
	void playFrom(const deluge::model::DrumPlays& plays, uint32_t stamp = 0) noexcept;
	/// @return [audio] The stamp of the plays it last took (playFrom()): a table entry of that stamp holds them.
	[[nodiscard]] uint32_t playedStamp() const noexcept { return playedStamp_; }
	/// @return [interaction] What the drum's arp generated as it plays (its randomizer's locked values and its note
	///         pattern), copied with the render held off.
	[[nodiscard]] ArpGeneratedState arpGeneratedAsPlayed() const;
	/// @return [interaction] The arp's settings as an off-render read takes them: its record's (model::recorded_arp),
	///         or, for a drum not yet bound, the arp itself, which holds what a load read until the drum is adopted
	///         (the render reaches no unbound drum).
	[[nodiscard]] ArpeggiatorSettings recordedArp() const;
	/// @return [interaction] The arp a save writes: its settings as recordedArp(), and what it generated as it played
	///         (arpGeneratedAsPlayed()).
	[[nodiscard]] ArpeggiatorSettings arpAsSaved() const;
	/// @return [audio] What the render plays from this drum outside its arp: the channel and note of the plays the last
	///         table it took carried, or of its seed.
	[[nodiscard]] const deluge::model::DrumPlayed& played() const noexcept {
#ifdef DELUGE_HOST
		if (!playsSeeded_) {
			deluge::note_plays_unseeded();
		}
#endif
		return played_;
	}
	/// @brief [interaction] Seeds what the render plays from this drum with its record's plays, the render held off: a
	///        drum the render reaches before any table names it (Song::adoptDrum) plays its record.
	void seedPlayed();
	/// @brief Takes what the engine plays from the drum's record (a non-audio drum's channel and note).
	virtual void projectRecord() {}
	/// The name a drum not yet bound holds (see setName); empty once its record has taken it.
	std::string unbound_name_;

private:
	deluge::model::DrumPlayed played_{}; ///< [audio] What the render plays outside the arp: see played()
	uint32_t playedStamp_{0};            ///< [audio] The stamp of the plays it last took: see playedStamp()
	/// [audio] The generated values the plays last carried: the arp takes a table's when they differ (playFrom).
	std::optional<ArpGeneratedState> playedGenerated_;
#ifdef DELUGE_HOST
	bool playsSeeded_{false}; ///< Whether played_ was ever set: a render read before is counted
#endif

public:
	void recordNoteOnEarly(int32_t velocity, bool noteTailsAllowed);
	void expressionEventPossiblyToRecord(ModelStackWithTimelineCounter* modelStack, int16_t newValue,
	                                     int32_t expressionDimension, int32_t level);
	virtual void expressionEvent(int32_t newValue, int32_t expressionDimension) {}
	/// @brief A per-note expression lane of this drum's row moved to @p newValue. A drum disregards the note: a row's
	///        notes are all its own.
	virtual void polyphonicExpressionEventOnChannelOrNote(int32_t newValue, int32_t expressionDimension,
	                                                      int32_t channelOrNoteNumber,
	                                                      MIDICharacteristic whichCharacteristic) {}
	void getCombinedExpressionInputs(int16_t* combined);
};
