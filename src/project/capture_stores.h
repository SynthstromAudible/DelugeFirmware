/*
 * Copyright © 2026 Synthstrom Audible Limited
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
/// @file
/// @brief The record stores an undo step holds versions of. A store declares itself once, as a traits struct (its key,
/// its record, the sink a write of it notes into); a transaction (transaction.cppm) and the step's pairs walk the
/// list.

#include "project/arrangement.h"
#include "project/backed_params.h"
#include "project/baselines.h"
#include "project/clip_mode.h"
#include "project/doc_audio_clip.h"
#include "project/doc_clip_fields.h"
#include "project/doc_drum.h"
#include "project/doc_note_row.h"
#include "project/doc_output.h"
#include "project/edit_guard.h"
#include "project/fx_chain.h"
#include "project/lane_access.h"
#include "project/mapping_table.h"
#include "project/note_address.h"
#include "project/param_address.h"
#include "project/param_automation.h"
#include "project/param_store_map.h"
#include "project/record_store.h"
#include "project/row_access.h"
#include "project/scale_settings.h"
#include "project/shared.h"
#include "project/song_settings.h"
#include "project/topology/ids.h"
#include "project/topology/topology.h"

import std.compat;
import deluge.project.clip_places;
import deluge.project.row_order;
import deluge.project.takes;

namespace deluge::project {

class Song;

/// @brief A store an undo step holds versions of: its records' key and type, its live version of a key, a restore
///        that notes what it replaces into what it is given, and the sink a write of it notes into (Noted).
template <class S>
concept capture_store =
    requires(Song& song, const Song& read, const S::Key& key, Shared<typename S::Record> version, S::Noted noted) {
	    { S::live(read, key) } -> std::same_as<Shared<typename S::Record>>;
	    S::restore(song, key, std::move(version), noted);
    };

/// @brief The stores a capture walks, in the order a step restores them.
template <capture_store... S>
struct StoreList {};

/// @brief The outputs' records, by output id.
struct OutputRecords {
	using Key = uint32_t;
	using Record = DocOutput;
	using Noted = RecordStore<Key, Record>::Noted;
	[[nodiscard]] static Shared<Record> live(const Song& song, const Key& key);
	static void restore(Song& song, const Key& key, Shared<Record> version, const Noted& by);
};

/// @brief Each owner's baselines.
struct BaselineRecords {
	using Key = OwnerId;
	using Record = DocBaselines;
	using Noted = RecordStore<Key, Record>::Noted;
	[[nodiscard]] static Shared<Record> live(const Song& song, const Key& key);
	static void restore(Song& song, const Key& key, Shared<Record> version, const Noted& by);
};

/// @brief The topology's tracks.
struct TrackRecords {
	using Key = TrackId;
	using Record = Track;
	using Noted = Topology::TrackNoted;
	[[nodiscard]] static Shared<Record> live(const Song& song, const Key& key);
	static void restore(Song& song, const Key& key, Shared<Record> version, const Noted& by);
};

/// @brief The topology's track order. It has no parts: a change behind the step is a clash.
struct TrackOrderRecord {
	using Key = std::monostate;
	using Record = TrackOrder;
	using Noted = Topology::OrderNoted;
	[[nodiscard]] static Shared<Record> live(const Song& song, const Key& key);
	static void restore(Song& song, const Key& key, Shared<Record> version, const Noted& by);
};

/// @brief Each clip's place (its list, order and track), by clip id. A clip a version brings back is
///        made by the engine's clips stage, at the restore's operation end; one with no version is taken out there.
struct ClipPlaceRecords {
	using Key = ClipId;
	using Record = ClipPlace;
	using Noted = ClipPlaces::Noted;
	[[nodiscard]] static Shared<Record> live(const Song& song, const Key& key);
	static void restore(Song& song, const Key& key, Shared<Record> version, const Noted& by);
};

/// @brief The kit rows' drum records, by drum id.
struct DrumRecords {
	using Key = uint32_t;
	using Record = DocDrum;
	using Noted = RecordStore<Key, Record>::Noted;
	[[nodiscard]] static Shared<Record> live(const Song& song, const Key& key);
	static void restore(Song& song, const Key& key, Shared<Record> version, const Noted& by);
};

/// @brief The song's key and user scale (SongKey). A version is a copy, and a restore copies one into the live key in
///        place (ScaleSettings), which the render reads. It has no parts: a change behind the step is a clash.
struct ScaleRecord {
	using Key = std::monostate;
	using Record = SongKey;
	using Noted = SongKeyNoted;
	/// @return A copy of the song's key (Song::song_key_version).
	[[nodiscard]] static Shared<Record> live(const Song& song, const Key& key);
	/// @brief The song's key takes @p version's values in place; no version changes nothing. @p by is not taken: a
	///        swap in place makes no version to note.
	static void restore(Song& song, const Key& key, const Shared<Record>& version, const Noted& by);
};

/// @brief Each instrument clip's mode, by clip id.
struct ClipModeRecords {
	using Key = uint32_t;
	using Record = DocClipMode;
	using Noted = RecordStore<Key, Record>::Noted;
	[[nodiscard]] static Shared<Record> live(const Song& song, const Key& key);
	static void restore(Song& song, const Key& key, Shared<Record> version, const Noted& by);
};

/// @brief Each audio clip's descriptor record (its sample and settings), by clip id.
struct AudioClipRecords {
	using Key = uint32_t;
	using Record = DocAudioClip;
	using Noted = RecordStore<Key, Record, ModelEdit::ClipRecord, ModelEdit::ClipRecord>::Noted;
	[[nodiscard]] static Shared<Record> live(const Song& song, const Key& key);
	static void restore(Song& song, const Key& key, Shared<Record> version, const Noted& by);
};

/// @brief Each clip's own fields (DocClip::fields), by clip id. A version is a copy, and a restore copies one into the
///        live record: no step shares the record the render writes in place. A clip that is gone is left alone.
struct ClipFieldRecords {
	using Key = uint32_t;
	using Record = DocClipFields;
	using Noted = ClipFieldsNoted;
	/// @return A copy of the clip's fields (Song::clip_fields_version); none where the clip is gone.
	[[nodiscard]] static Shared<Record> live(const Song& song, const Key& key);
	/// @brief The clip's fields take @p version's values in place; a gone clip, or no version, changes nothing. @p by
	///        is not taken: a swap in place makes no version to note.
	static void restore(Song& song, const Key& key, const Shared<Record>& version, const Noted& by);
};

/// @brief Each note row, by its clip and id: its fields part by part and its notes note by note (doc_note_row.h). A
///        row a version brings back is made (Song::make_note_row), one with no version dropped (Song::drop_note_row),
///        through the song's row access; a row of a clip that is gone is left alone.
struct NoteRowRecords {
	using Key = NoteRowAddress;
	using Record = DocNoteRow;
	using Noted = RowNoted;
	/// @return The row as a version (Song::note_row_version); none where its clip or row is gone.
	[[nodiscard]] static Shared<Record> live(const Song& song, const Key& key);
	/// @brief The row takes @p version's fields and notes, made first where the clip lacks it; no version drops it.
	///        @p by is not taken: the row is made and dropped through the song's row access, which finds the open
	///        recorder of the app holding the row, and its fields are swapped in place.
	static void restore(Song& song, const Key& key, const Shared<Record>& version, const Noted& by);
	/// @return Whether @p a and @p b are the same version of a row: its fields and its notes.
	[[nodiscard]] static bool same(const Record& a, const Record& b) { return a.same_as(b); }
};

/// @brief Each kit clip's row order, by clip id: its rows' ids in order (row_order.cppm). It has no parts: a change
///        behind the step is a clash. Read and put back through the song's row access, as the order is the clip's rows'
///        own; a clip ordered by pitch, or gone, has none and is left alone.
struct RowOrderRecords {
	using Key = uint32_t;
	using Record = RowOrder;
	using Noted = RowOrderNoted;
	/// @return The clip's order as a version (Song::row_order_version); none for a clip ordered by pitch, or gone.
	[[nodiscard]] static Shared<Record> live(const Song& song, const Key& key);
	/// @brief The clip's rows take @p version's order (Song::reorder_rows); no version changes nothing. @p by is not
	///        taken: the rows move through the song's row access.
	static void restore(Song& song, const Key& key, const Shared<Record>& version, const Noted& by);
};

/// @brief Each clip's own param manager (an audio or MIDI clip's), by clip id.
struct ClipParamRecords {
	using Key = uint32_t;
	using Record = DocParamManager;
	using Noted = ParamStoreMap<Key>::Noted;
	[[nodiscard]] static Shared<Record> live(const Song& song, const Key& key);
	static void restore(Song& song, const Key& key, Shared<Record> version, const Noted& by);
};

/// @brief Each instrument's and drum's param managers: its clipless one, and one per clip of it.
struct BackedParamRecords {
	using Key = BackedParamKey;
	using Record = DocParamManager;
	using Noted = ParamStoreMap<Key>::Noted;
	[[nodiscard]] static Shared<Record> live(const Song& song, const Key& key);
	static void restore(Song& song, const Key& key, Shared<Record> version, const Noted& by);
};

/// @brief Each param lane, by its address exactly (never following a take): its clip offset, absolute flag and nodes
///        version. It has no parts: a lane changed behind the step is a clash. A lane's content is this store's; the
///        param managers' records hold which lanes exist. Read and restored through the song's lane access, so a
///        lane the app holds outside the tree (a melodic note row's) is one too.
struct ParamLaneRecords {
	using Key = ParamAddress;
	using Record = DocAutoParam;
	using Noted = LaneNoted;
	/// @return The lane's value, its nodes version shared; no version where its owner holds no such lane.
	[[nodiscard]] static Shared<Record> live(const Song& song, const Key& key);
	/// @brief The lane takes @p version's value, made first where its owner drops lanes and lacks it (Song::make_lane);
	///        no version takes it away there, and elsewhere leaves it unautomated at offset 0 (Song::drop_lane). A lane
	///        the access can neither reach nor make is left alone. @p by is not taken: the lane is reached through the
	///        song's lane access, which finds the open recorder of the app holding the lane.
	static void restore(Song& song, const Key& key, const Shared<Record>& version, const Noted& by);
	/// @return Whether @p lane plays as no lane does: unautomated at offset 0. A pair judges such a lane and an absent
	///         one the same, as a look-up may make a dropped lane again, empty.
	[[nodiscard]] static bool plays_as_absent(const Record& lane) {
		return lane.nodes().empty() && lane.clip_offset == 0;
	}
	/// @return Whether @p a and @p b are the same version of a lane: its value and its node-state id, which a pair
	///         judges the lane by; a rewrite to the same nodes is a change.
	[[nodiscard]] static bool same(const Record& a, const Record& b) {
		return a == b && a.node_state() == b.node_state();
	}
};

/// @brief The song's session macro table, one part per slot (arrangement.h).
struct SessionMacrosRecord {
	using Key = std::monostate;
	using Record = SessionMacros;
	using Noted = NotedRecord<Record>::Noted;
	[[nodiscard]] static Shared<Record> live(const Song& song, const Key& key);
	static void restore(Song& song, const Key& key, Shared<Record> version, const Noted& by);
};

/// @brief The song master's effects. It has no parts: a change behind the step to any of it is a clash.
struct MasterChainRecord {
	using Key = std::monostate;
	using Record = FxChain;
	using Noted = NotedRecord<Record>::Noted;
	[[nodiscard]] static Shared<Record> live(const Song& song, const Key& key);
	static void restore(Song& song, const Key& key, Shared<Record> version, const Noted& by);
};

/// @brief The song's own settings, as one record of parts (song_settings.h).
struct SongSettingsRecord {
	using Key = std::monostate;
	using Record = SongSettings;
	using Noted = NotedRecord<Record, ModelEdit::Settings>::Noted;
	[[nodiscard]] static Shared<Record> live(const Song& song, const Key& key);
	static void restore(Song& song, const Key& key, Shared<Record> version, const Noted& by);
};

/// @brief The song's MIDI-learned mappings, as one list. It has no parts: a change behind the step is a clash.
struct MappingRecords {
	using Key = std::monostate;
	using Record = MappingTable::Entries;
	using Noted = MappingTable::Noted;
	[[nodiscard]] static Shared<Record> live(const Song& song, const Key& key);
	static void restore(Song& song, const Key& key, Shared<Record> version, const Noted& by);
};

/// @brief What each recording pass began and the launches clips took, by kind and clip (takes.cppm). It has no parts.
///        The take follower follows its pairs after the step's other records are back, whichever way.
struct TakeRecords {
	using Key = TakeKey;
	using Record = TakeMark;
	using Noted = TakeStore::Noted;
	[[nodiscard]] static Shared<Record> live(const Song& song, const Key& key);
	static void restore(Song& song, const Key& key, Shared<Record> version, const Noted& by);
};

/// @brief The stores a song's undo steps hold versions of. The order restores after the tracks, which it names, the
///        clips' places after the tracks they name and before every record of a clip, the session macros after the
///        clips' places and tracks their slots name, the param managers after the drums, so a kit row's drum is there
///        when its managers follow, the song's key before the clips' modes and their rows, so the views lay the rows
///        out by the key they go back under, the note rows before the lanes, so a row a step brings back is there when
///        its lanes are, a kit clip's row order after its rows (the rows it orders are made and dropped first), the
///        lanes after the managers that hold them, a clip's mode before its records, a clip's fields before its rows (a
///        length put back after them would trim what they put back), and the song's settings after the clips their
///        sync scaling names, and the take records last: the take follower follows them once every other record is
///        back, so no slot needs to order them.
using CapturedStores =
    StoreList<OutputRecords, BaselineRecords, TrackRecords, TrackOrderRecord, ClipPlaceRecords, SessionMacrosRecord,
	          DrumRecords, ScaleRecord, ClipModeRecords, AudioClipRecords, ClipFieldRecords, NoteRowRecords,
	          RowOrderRecords, ClipParamRecords, BackedParamRecords, ParamLaneRecords, MasterChainRecord,
	          SongSettingsRecord, MappingRecords, TakeRecords>;

} // namespace deluge::project
