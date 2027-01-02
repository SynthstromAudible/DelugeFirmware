/*
 * Copyright © 2024 Synthstrom Audible Limited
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

#include "project/arrangement.h"
#include "project/audio_clip_structure.h"
#include "project/backed_params.h"
#include "project/baselines.h"
#include "project/chain_writer.h"
#include "project/clip_address.h"
#include "project/clip_mode.h"
#include "project/clip_params.h"
#include "project/clip_structure.h"
#include "project/controller_mapping.h"
#include "project/doc_audio_clip.h"
#include "project/doc_clip.h"
#include "project/doc_clip_fields.h"
#include "project/drum_structure.h"
#include "project/edit_guard.h"
#include "project/fx_chain.h"
#include "project/instrument_slot.h"
#include "project/lane_access.h"
#include "project/mapping_table.h"
#include "project/metadata.h"
#include "project/note_address.h"
#include "project/output_structure.h"
#include "project/param_address.h"
#include "project/param_automation.h"
#include "project/record_store.h"
#include "project/recorder.h"
#include "project/row_access.h"
#include "project/scale_settings.h"
#include "project/shared.h"
#include "project/slot_writer.h"
#include "project/song_settings.h"
#include "project/topology/ids.h"
#include "project/topology/topology.h"
import std.compat;
import deluge.project.clip_places;
import deluge.project.takes;

namespace deluge::project {

/// @brief The song's key and user scale, as written: each in place in ScaleSettings (Song::write_song_key). The handle
///        holds the render off while it lives, as ScaleRecord's restore does, so the render never reads a key half
///        written: take it for one statement's write.
class SongKeyWrite {
public:
	explicit SongKeyWrite(ScaleSettings& scale) noexcept : scale_(&scale) {}
	SongKeyWrite(const SongKeyWrite&) = delete;
	SongKeyWrite& operator=(const SongKeyWrite&) = delete;
	SongKeyWrite(SongKeyWrite&&) = delete;
	SongKeyWrite& operator=(SongKeyWrite&&) = delete;
	~SongKeyWrite() = default;
	/// @return The key, to write.
	[[nodiscard]] music::Key& key() const noexcept { return scale_->key; }
	/// @return The user scale, to write.
	[[nodiscard]] music::PitchClassSet& user_scale() const noexcept { return scale_->user_scale_notes; }

private:
	EditGuard guard_{ModelEdit::Nodes};
	ScaleSettings* scale_;
};

/// @brief The project model: a song's persistent musical state as host data.
///
/// The engine `::Song` holds one as `project`, beside the live engine objects (clips, outputs, the master effect
/// chain) it holds itself (`::Song::live`); access is `currentSong->project.<component>.<field>`.
class Song {
public:
	Song();

	/// @brief This song's identity: no other song made in this run has it, even one made where this one was.
	[[nodiscard]] uint64_t identity() const { return identity_; }

	/// @brief Id-addressable DOM param resolution: map a stable `ParamAddress` to the live `DocAutoParam` in the tree
	/// (song-global → `master_params`; clips → the per-clip store by id).
	///
	/// This is the seam that lets param ops resolve by id rather than a threaded ModelStack.
	/// @param address The lane's stable address.
	/// @return The lane, or nullptr when the address names an owner/lane that is not tree-resident, so callers fall
	/// back to the engine resolution path.
	/// The lane's manager and the lane are noted first by @p by.
	DocAutoParam* resolve_param(const ParamAddress& address, Recorder by);
	/// @brief The lane @p address names, to read: as resolveParam(), but it copies no manager a step holds (a write's
	///        copy), so a reader leaves every version where it is.
	[[nodiscard]] const DocAutoParam* read_param(const ParamAddress& address) const;

	/// @brief The lane @p address names, to read, through the installed access (the tree's, or the app's).
	[[nodiscard]] const DocAutoParam* read_lane(const ParamAddress& address) const;
	/// @brief The lane @p address names, to write, through the installed access; its value as it stands is noted
	///        first (note_lane).
	[[nodiscard]] DocAutoParam* write_lane(const ParamAddress& address);
	/// @brief The lane @p address names, to write, made first where its owner lacks it and drops lanes (a CC's entry):
	///        a restore bringing a lane back. Unnoted: the lane store's restore is the write's record.
	/// @return The lane, or nullptr where the access can neither reach nor make it.
	[[nodiscard]] DocAutoParam* make_lane(const ParamAddress& address);
	/// @brief Takes the lane @p address names away where its owner drops lanes (a CC's entry), else leaves it
	///        unautomated at offset 0: a restore to a version with no lane. Unnoted, as make_lane().
	/// @return Whether the lane was held.
	bool drop_lane(const ParamAddress& address);
	/// @brief @p access reaches the lanes from now on; a default-made one reaches the tree's alone.
	void set_lane_access(LaneAccess access) noexcept { lane_access_.hook = access; }
	/// @brief Runs the lane hook with @p lane's value as it stands, before @p address's lane is written. With no hook,
	///        notes nothing.
	/// It is noted by @p by.
	void note_lane(const ParamAddress& address, const DocAutoParam& lane, Recorder by) const;
	/// @brief Runs the lane hook with @p address's lane as it stands, none where its owner lacks it: before a structure
	///        write makes, moves or drops it (a CC joining or leaving its clip).
	/// It is noted by @p by.
	void note_lane_as_is(const ParamAddress& address, Recorder by) const;

	/// @brief The record of the note row @p address names, or nullptr where its clip or row is gone.
	[[nodiscard]] const DocNoteRow* read_note_row(const NoteRowAddress& address) const;
	/// @brief The row @p address names as a version, its notes' chunks shared. No version where its clip or row is
	///        gone.
	[[nodiscard]] Shared<DocNoteRow> note_row_version(const NoteRowAddress& address) const;
	/// @brief The record of the row @p address names, to write, made first from @p version (its y and id) where the
	///        clip lacks it: a restore bringing a row back. Unnoted: the row store's restore is the write's record.
	/// @return The record, or nullptr where the clip is gone or the access makes no row.
	[[nodiscard]] DocNoteRow* make_note_row(const NoteRowAddress& address, const DocNoteRow& version);
	/// @brief Takes the row @p address names away: a restore to a version with no row. Unnoted, as make_note_row().
	/// @return Whether the row was held.
	bool drop_note_row(const NoteRowAddress& address);
	/// @return @p clip's row order as a version (RowAccess::order); none for a clip ordered by pitch, or gone.
	[[nodiscard]] Shared<RowOrder> row_order_version(ClipId clip) const;
	/// @brief Runs the row-order hook with @p clip's order as it stands, before a write makes, drops or moves one of
	///        its rows. With no hook, a write under LaneWrite::Unrecorded clears the history and any other recorded
	///        write is an unheld edit; a clip ordered by pitch notes nothing.
	/// It is noted by @p by.
	void note_row_order(ClipId clip, Recorder by) const;
	/// @brief @p clip's rows take @p order (RowAccess::reorder): an undo putting a kit clip's order back. Unnoted, as
	///        make_note_row().
	void reorder_rows(ClipId clip, const RowOrder& order);
	/// @return Whether @p clip's rows are ordered by pitch (RowAccess::orders_by_pitch).
	[[nodiscard]] bool orders_rows_by_pitch(ClipId clip) const;
	/// @brief @p access reaches the rows from now on; a default-made one makes and drops none.
	void set_row_access(RowAccess access) noexcept { row_access_.hook = access; }
	/// @brief Runs the row hook with @p row as it stands, before it is written. With no hook, notes nothing. A record
	///        not bound to a row (no id) is noted by none.
	/// It is noted by @p by.
	void note_row(const DocNoteRow& row, Recorder by) const;
	/// @brief Runs the row hook with the row @p address names as it stands, none where the clip lacks it: before a
	///        structure write makes or drops it.
	/// It is noted by @p by.
	void note_row_as_is(const NoteRowAddress& address, Recorder by) const;
	/// @brief @p changed runs whenever a row's record may have changed (RowsChanged). A copy of the song carries none.
	/// @return The hook it replaces.
	RowsChanged on_rows_changed(RowsChanged changed) noexcept { return std::exchange(rows_changed_.hook, changed); }
	/// @brief @p changed runs whenever a clip's fields or audio record may have changed (ClipChanged). A copy of the
	///        song carries none.
	/// @return The hook it replaces.
	ClipChanged on_clip_changed(ClipChanged changed) noexcept { return std::exchange(clip_changed_.hook, changed); }
	/// @brief Runs the clip hook for @p clip: its fields or its audio record are written, before or after the write
	///        within the same operation (the app reads them at the operation's end).
	void clip_changed(ClipId clip) const;

	/// @brief A copy of @p clip's fields, none where the clip is gone: what an undo step holds, never the live record,
	///        which the render writes in place (a take lengthening its clip).
	[[nodiscard]] Shared<DocClipFields> clip_fields_version(ClipId clip) const;
	/// @brief Runs the clip-fields hook with @p clip's fields as they stand, before they are written. With no hook, a
	///        write under LaneWrite::Unrecorded clears the history and any other recorded write is an unheld edit.
	/// It is noted by @p by.
	void note_clip_fields(ClipId clip, Recorder by) const;
	/// @brief @p clip's fields, to write, noted first (note_clip_fields); nullptr where the clip is gone.
	/// It is noted by @p by.
	[[nodiscard]] DocClipFields* write_clip_fields(ClipId clip, Recorder by);

	/// @brief A copy of the song's key and user scale: what an undo step holds (ScaleRecord).
	[[nodiscard]] Shared<SongKey> song_key_version() const;
	/// @brief The song's key and user scale, to write, noted first (ScaleRecord). With no transaction, a write under
	///        LaneWrite::Unrecorded clears the history and any other recorded write is an unheld edit.
	/// It is noted by @p by.
	[[nodiscard]] SongKeyWrite write_song_key(Recorder by);

	/// @brief The slot @p address names (a synth track's or a sound kit row's instrument), to read, or nullptr when
	/// its owner has no record or no slot. Valid until the owner's record is next written.
	/// @param address The slot's address.
	/// @return The slot, or nullptr.
	[[nodiscard]] const InstrumentSlot* resolveSlot(SlotAddress address) const;
	/// @brief The slot @p address names, to write (or to make), through its owner's record write; nullopt when its
	/// owner has no record.
	/// @param address The slot's address.
	/// @return The owner's slot writer, or nullopt.
	/// The owner's record is noted first by @p by.
	[[nodiscard]] std::optional<SlotWriter> write_slot(SlotAddress address, Recorder by);
	/// @brief Whether something besides the song holds the version of the record the slot @p address names is in: a
	/// write of the slot would copy the record first.
	/// @param address The slot's address.
	/// @return Whether the owner's record is held, or (an output's) its instrument part; false when there is none.
	[[nodiscard]] bool slot_held(SlotAddress address) const;
	/// @brief The controller mappings @p address names: an output's or a kit row's, or nullptr for an output or a drum
	/// this song has no record of, and for the song, whose mod knobs hold no record.
	/// @param address The controls' address.
	/// @return The mappings, or nullptr.
	/// The owner's record is noted first by @p by.
	std::vector<ControllerMapping>* write_controls(ControlsAddress address, Recorder by);
	/// @brief The controls @p address names, to read; nullptr where resolveControls finds none. Valid until the owner's
	/// record is next written.
	/// @param address The controls' address.
	/// @return The mappings, or nullptr.
	[[nodiscard]] const std::vector<ControllerMapping>* controls(ControlsAddress address) const;
	/// @brief The chain @p address names, to read: a kit's or an audio track's, or the master's; nullptr for an output
	/// this song has no record of or whose record holds no chain. Valid until the owner's record is next written.
	/// @param address The chain's address.
	/// @return The chain, or nullptr.
	[[nodiscard]] const FxChain* resolveChain(ChainAddress address) const;
	/// @brief The chain @p address names, to write, through its owner's record write; nullopt where resolveChain finds
	/// none.
	/// @param address The chain's address.
	/// @return The chain's writer, or nullopt.
	/// The owner's record is noted first by @p by.
	[[nodiscard]] std::optional<ChainWriter> write_chain(ChainAddress address, Recorder by);

	/// @brief Find a clip's DOM-owned structural record.
	///
	/// The DocClip is the sole storage for the clip's loop_length/colour/section/launch. Mirrors resolveParam's CLIP
	/// branch.
	/// @param address The clip's address.
	/// @return The record, or nullptr if it is not tree-resident.
	DocClip* resolveClip(const ClipAddress& address);
	/// @brief A clip's structural record, read through a const song.
	/// @param address The clip's address.
	/// @return The record, or nullptr if it is not tree-resident.
	[[nodiscard]] const DocClip* resolveClip(const ClipAddress& address) const;
	/// @brief A clip's structural record, created if absent (bound as the clip's authoritative `docClip_` in the Clip
	/// constructor).
	/// @param address The clip's address.
	/// @return The clip's DocClip.
	DocClip& getOrCreateDocClip(const ClipAddress& address);
	/// @brief Drop a clip's structural record when the clip is destructed, so the store doesn't accumulate dead
	/// entries.
	/// @param address The clip's address.
	void removeDocClip(const ClipAddress& address);

	/// @brief A write of an AudioClip's versioned DocAudioClip, made if absent (the AudioClip reads and writes it
	/// through doc() and docWrite()). A separate store from DocClip.
	/// @param address The clip's address.
	/// @return The clip's DocAudioClip.
	/// The record is noted first by @p by.
	RecordWriter<DocAudioClip> write_audio_clip(const ClipAddress& address, Recorder by);
	/// @brief Drop an AudioClip's descriptor record on destruction.
	/// @param address The clip's address.
	/// The removal is noted by @p by.
	void remove_audio_clip(const ClipAddress& address, Recorder by);

	Metadata metadata;
	ScaleSettings scale;
	Arrangement arrangement;

	/// The song's own effect params (the host chain's table's ids): the authority for their values and
	/// automation, projected into the engine's master chain.
	DocParamManager master_params;
	/// Every MIDI-learned binding of the song, keyed by what it controls.
	MappingTable mappings;
	/// The song master's effects: refreshed from the runtime at load, written by its Edits. Always holds a chain.
	/// Public, as every other part of the song.
	NotedRecord<FxChain> master_effects{// NOLINT(cppcoreguidelines-non-private-member-variables-in-classes)
	                                    Shared<FxChain>::make()};
	ClipParams clip_params;     // per-clip automation stores, keyed by Clip::id (id-addressable node storage)
	BackedParams backed_params; // instrument-shared automation, keyed by (owner, clip) — persistent form of ParamBackup
	/// Each owner's baselines: the values its sets' lanes are offsets from (project/baselines.h). Public, as every
	/// other part of the song.
	Baselines baselines;                     // NOLINT(cppcoreguidelines-non-private-member-variables-in-classes)
	ClipStructure clip_structure;            // per-clip structural records (loop_length…), keyed by Clip::id
	DrumStructure drum_structure;            // per-drum structural records (channel/note…), keyed by Drum::id
	AudioClipStructure audio_clip_structure; // per-AudioClip descriptor records, keyed by Clip::id
	OutputStructure output_structure;        // per-output identity records (name/colour…), keyed by Output::id
	/// The song's own settings as set: tempo, clock scale, sync scaling, groove, reverb, disabled scales, knob mode.
	/// The clock plays them composed with what plays on its own. Public, as every other part of the song.
	// NOLINTNEXTLINE(cppcoreguidelines-non-private-member-variables-in-classes)
	NotedRecord<SongSettings, ModelEdit::Settings> settings{Shared<SongSettings>::make()};
	/// The session macro table: what each assignable slot does. Every write is noted (a step holds it). Public, as
	/// every other part of the song.
	// NOLINTNEXTLINE(cppcoreguidelines-non-private-member-variables-in-classes)
	NotedRecord<SessionMacros> session_macros{Shared<SessionMacros>::make()};
	/// What matching an external clock adds to the clock scale while the song plays: the clock's, published for what
	/// shows; never saved, never undone.
	int32_t clock_match = 0; // NOLINT(cppcoreguidelines-non-private-member-variables-in-classes)

	/// @return The input tick magnitude the clock plays: the settings' with the clock's match.
	[[nodiscard]] int32_t playing_input_tick_magnitude() const {
		return settings.get()->input_tick_magnitude() + clock_match;
	}
	/// Each instrument clip's mode (scale mode), keyed by Clip::id. Public, as every other part of the song.
	ClipModes clip_modes; // NOLINT(cppcoreguidelines-non-private-member-variables-in-classes)
	/// The song's tracks, their devices and arrangement instances, in order.
	Topology topology;
	/// Each clip's list, place and track: the model holds a clip exactly while it has a place.
	ClipPlaces clip_places; // NOLINT(cppcoreguidelines-non-private-member-variables-in-classes)
	/// What each recording pass began and the launches clips took from the clips they replaced (takes.cppm): state the
	/// take follower follows on undo and redo. Never saved: a load makes a song with none.
	TakeStore takes; // NOLINT(cppcoreguidelines-non-private-member-variables-in-classes)

	/// @brief The track a clip belongs to (ClipPlaces::track_of).
	/// @param clip A clip's id.
	/// @return The track's id, or nullopt for a clip the model does not hold.
	[[nodiscard]] std::optional<TrackId> track_of(ClipId clip) const { return clip_places.track_of(clip); }

private:
	/// @brief The next identity: counts up for the whole run.
	static uint64_t nextIdentity();
	/// @brief Runs the rows-changed hook for @p row of @p clip (none: its row list).
	void rows_changed(ClipId clip, std::optional<NoteRowId> row) const;
	void note_lane_by(const ParamAddress& address, const DocAutoParam& lane, const LaneNoted& noted) const;
	void note_lane_as_is_by(const ParamAddress& address, const LaneNoted& noted) const;
	void note_row_by(const DocNoteRow& row, const RowNoted& noted) const;
	void note_row_as_is_by(const NoteRowAddress& address, const RowNoted& noted) const;
	void note_clip_fields_by(ClipId clip, const ClipFieldsNoted& noted) const;
	void note_row_order_by(ClipId clip, const RowOrderNoted& noted) const;
	DocClipFields* write_clip_fields_by(ClipId clip, const ClipFieldsNoted& noted);

	uint64_t identity_{nextIdentity()};
	OwnHook<LaneAccess> lane_access_;
	OwnHook<RowAccess> row_access_;
	OwnHook<RowsChanged> rows_changed_;
	OwnHook<ClipChanged> clip_changed_;
};

} // namespace deluge::project
