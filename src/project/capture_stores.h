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
/// its record, how a capture frame reaches it); the capture (version_capture.h) and the step's pairs walk the list.

#include "project/backed_params.h"
#include "project/baselines.h"
#include "project/clip_mode.h"
#include "project/doc_audio_clip.h"
#include "project/doc_drum.h"
#include "project/doc_output.h"
#include "project/fx_chain.h"
#include "project/mapping_table.h"
#include "project/param_address.h"
#include "project/param_automation.h"
#include "project/param_store_map.h"
#include "project/record_store.h"
#include "project/shared.h"
#include "project/song_settings.h"
#include "project/topology/ids.h"
#include "project/topology/topology.h"

import std.compat;

namespace deluge::project {

class Song;

/// @brief A store an undo step holds versions of: its records' key and type, its live version of a key, a restore,
///        and the hook a capture frame swaps in to see each record's version before a write.
template <class S>
concept capture_store =
    requires(Song& song, const Song& read, const S::Key& key, Shared<typename S::Record> version, S::Noted noted) {
	    { S::live(read, key) } -> std::same_as<Shared<typename S::Record>>;
	    S::restore(song, key, std::move(version));
	    { S::on_noted(song, noted) } -> std::same_as<typename S::Noted>;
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
	static void restore(Song& song, const Key& key, Shared<Record> version);
	static Noted on_noted(Song& song, Noted noted);
};

/// @brief Each owner's baselines.
struct BaselineRecords {
	using Key = OwnerId;
	using Record = DocBaselines;
	using Noted = RecordStore<Key, Record>::Noted;
	[[nodiscard]] static Shared<Record> live(const Song& song, const Key& key);
	static void restore(Song& song, const Key& key, Shared<Record> version);
	static Noted on_noted(Song& song, Noted noted);
};

/// @brief The topology's tracks.
struct TrackRecords {
	using Key = TrackId;
	using Record = Track;
	using Noted = Topology::TrackNoted;
	[[nodiscard]] static Shared<Record> live(const Song& song, const Key& key);
	static void restore(Song& song, const Key& key, Shared<Record> version);
	static Noted on_noted(Song& song, Noted noted);
};

/// @brief The topology's track order. It has no parts: a change behind the step is a clash.
struct TrackOrderRecord {
	using Key = std::monostate;
	using Record = TrackOrder;
	using Noted = Topology::OrderNoted;
	[[nodiscard]] static Shared<Record> live(const Song& song, const Key& key);
	static void restore(Song& song, const Key& key, Shared<Record> version);
	static Noted on_noted(Song& song, Noted noted);
};

/// @brief The kit rows' drum records, by drum id.
struct DrumRecords {
	using Key = uint32_t;
	using Record = DocDrum;
	using Noted = RecordStore<Key, Record>::Noted;
	[[nodiscard]] static Shared<Record> live(const Song& song, const Key& key);
	static void restore(Song& song, const Key& key, Shared<Record> version);
	static Noted on_noted(Song& song, Noted noted);
};

/// @brief Each instrument clip's mode, by clip id.
struct ClipModeRecords {
	using Key = uint32_t;
	using Record = DocClipMode;
	using Noted = RecordStore<Key, Record>::Noted;
	[[nodiscard]] static Shared<Record> live(const Song& song, const Key& key);
	static void restore(Song& song, const Key& key, Shared<Record> version);
	static Noted on_noted(Song& song, Noted noted);
};

/// @brief Each audio clip's descriptor record (its sample and settings), by clip id.
struct AudioClipRecords {
	using Key = uint32_t;
	using Record = DocAudioClip;
	using Noted = RecordStore<Key, Record>::Noted;
	[[nodiscard]] static Shared<Record> live(const Song& song, const Key& key);
	static void restore(Song& song, const Key& key, Shared<Record> version);
	static Noted on_noted(Song& song, Noted noted);
};

/// @brief Each clip's own param manager (an audio or MIDI clip's), by clip id.
struct ClipParamRecords {
	using Key = uint32_t;
	using Record = DocParamManager;
	using Noted = ParamStoreMap<Key>::Noted;
	[[nodiscard]] static Shared<Record> live(const Song& song, const Key& key);
	static void restore(Song& song, const Key& key, Shared<Record> version);
	static Noted on_noted(Song& song, Noted noted);
};

/// @brief Each instrument's and drum's param managers: its clipless one, and one per clip of it.
struct BackedParamRecords {
	using Key = BackedParamKey;
	using Record = DocParamManager;
	using Noted = ParamStoreMap<Key>::Noted;
	[[nodiscard]] static Shared<Record> live(const Song& song, const Key& key);
	static void restore(Song& song, const Key& key, Shared<Record> version);
	static Noted on_noted(Song& song, Noted noted);
};

/// @brief The song master's effects. It has no parts: a change behind the step to any of it is a clash.
struct MasterChainRecord {
	using Key = std::monostate;
	using Record = FxChain;
	using Noted = NotedRecord<Record>::Noted;
	[[nodiscard]] static Shared<Record> live(const Song& song, const Key& key);
	static void restore(Song& song, const Key& key, Shared<Record> version);
	static Noted on_noted(Song& song, Noted noted);
};

/// @brief The song's own settings, as one record of parts (song_settings.h).
struct SongSettingsRecord {
	using Key = std::monostate;
	using Record = SongSettings;
	using Noted = NotedRecord<Record>::Noted;
	[[nodiscard]] static Shared<Record> live(const Song& song, const Key& key);
	static void restore(Song& song, const Key& key, Shared<Record> version);
	static Noted on_noted(Song& song, Noted noted);
};

/// @brief The song's MIDI-learned mappings, as one list. It has no parts: a change behind the step is a clash.
struct MappingRecords {
	using Key = std::monostate;
	using Record = MappingTable::Entries;
	using Noted = MappingTable::Noted;
	[[nodiscard]] static Shared<Record> live(const Song& song, const Key& key);
	static void restore(Song& song, const Key& key, Shared<Record> version);
	static Noted on_noted(Song& song, Noted noted);
};

/// @brief The stores a song's undo steps hold versions of. The order restores after the tracks, which it names, the
/// param managers after the drums, so a kit row's drum is there when its managers follow, a clip's mode before its
/// records, and the song's settings after the clips their sync scaling names.
using CapturedStores = StoreList<OutputRecords, BaselineRecords, TrackRecords, TrackOrderRecord, DrumRecords,
                                 ClipModeRecords, AudioClipRecords, ClipParamRecords, BackedParamRecords,
                                 MasterChainRecord, SongSettingsRecord, MappingRecords>;

} // namespace deluge::project
