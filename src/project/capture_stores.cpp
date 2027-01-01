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
#include "project/capture_stores.h"

#include "project/arrangement.h"
#include "project/backed_params.h"
#include "project/baselines.h"
#include "project/clip_address.h"
#include "project/clip_mode.h"
#include "project/clip_params.h"
#include "project/doc_audio_clip.h"
#include "project/doc_clip.h"
#include "project/doc_clip_fields.h"
#include "project/doc_drum.h"
#include "project/doc_note_row.h"
#include "project/doc_output.h"
#include "project/edit_guard.h"
#include "project/fx_chain.h"
#include "project/mapping_table.h"
#include "project/param_automation.h"
#include "project/scale_settings.h"
#include "project/shared.h"
#include "project/song.h"
#include "project/song_settings.h"
#include "project/topology/ids.h"
#include "project/topology/topology.h"

import std.compat;

namespace deluge::project {

Shared<DocOutput> OutputRecords::live(const Song& song, const Key& key) {
	return song.output_structure.version(key);
}
void OutputRecords::restore(Song& song, const Key& key, Shared<Record> version, const Noted& by) {
	song.output_structure.restore(key, std::move(version), by);
}

Shared<DocBaselines> BaselineRecords::live(const Song& song, const Key& key) {
	return song.baselines.by_owner.version(key);
}
void BaselineRecords::restore(Song& song, const Key& key, Shared<Record> version, const Noted& by) {
	song.baselines.by_owner.restore(key, std::move(version), by);
}

Shared<Track> TrackRecords::live(const Song& song, const Key& key) {
	return song.topology.track_version(key);
}
void TrackRecords::restore(Song& song, const Key& key, Shared<Record> version, const Noted& by) {
	song.topology.restore_track(key, std::move(version), by);
}

Shared<TrackOrder> TrackOrderRecord::live(const Song& song, const Key& /*key*/) {
	return song.topology.order_version();
}
void TrackOrderRecord::restore(Song& song, const Key& /*key*/, Shared<Record> version, const Noted& by) {
	song.topology.restore_order(std::move(version), by);
}

Shared<ClipPlace> ClipPlaceRecords::live(const Song& song, const Key& key) {
	return song.clip_places.version(key);
}
void ClipPlaceRecords::restore(Song& song, const Key& key, Shared<Record> version, const Noted& by) {
	song.clip_places.restore(key, std::move(version), by);
}

Shared<DocDrum> DrumRecords::live(const Song& song, const Key& key) {
	return song.drum_structure.version(key);
}
void DrumRecords::restore(Song& song, const Key& key, Shared<Record> version, const Noted& by) {
	song.drum_structure.restore(key, std::move(version), by);
}

Shared<DocAudioClip> AudioClipRecords::live(const Song& song, const Key& key) {
	return song.audio_clip_structure.version(key);
}
void AudioClipRecords::restore(Song& song, const Key& key, Shared<Record> version, const Noted& by) {
	song.audio_clip_structure.restore(key, std::move(version), by);
	song.clip_changed(ClipId{key});
}

Shared<SongKey> ScaleRecord::live(const Song& song, const Key& /*key*/) {
	return song.song_key_version();
}
void ScaleRecord::restore(Song& song, const Key& /*key*/, const Shared<Record>& version, const Noted& /*by*/) {
	if (!version) {
		return;
	}
	// One swap the render sees whole: the root, the mode and the user scale change together
	const EditGuard guard{ModelEdit::Nodes};
	song.scale.key = version->key;
	song.scale.user_scale_notes = version->user_scale;
}

Shared<DocClipMode> ClipModeRecords::live(const Song& song, const Key& key) {
	return song.clip_modes.version(key);
}
void ClipModeRecords::restore(Song& song, const Key& key, Shared<Record> version, const Noted& by) {
	song.clip_modes.restore(key, std::move(version), by);
}

Shared<DocParamManager> ClipParamRecords::live(const Song& song, const Key& key) {
	return song.clip_params.by_id.version(key);
}
void ClipParamRecords::restore(Song& song, const Key& key, Shared<Record> version, const Noted& by) {
	song.clip_params.by_id.restore(key, std::move(version), by);
}

Shared<DocParamManager> BackedParamRecords::live(const Song& song, const Key& key) {
	return song.backed_params.by_owner.version(key);
}
void BackedParamRecords::restore(Song& song, const Key& key, Shared<Record> version, const Noted& by) {
	song.backed_params.by_owner.restore(key, std::move(version), by);
}

Shared<DocAutoParam> ParamLaneRecords::live(const Song& song, const Key& key) {
	const DocAutoParam* lane = song.read_lane(key);
	return lane != nullptr ? Shared<DocAutoParam>::make(*lane) : Shared<DocAutoParam>{};
}
void ParamLaneRecords::restore(Song& song, const Key& key, const Shared<Record>& version, const Noted& /*by*/) {
	if (!version) {
		(void)song.drop_lane(key);
		return;
	}
	DocAutoParam* lane = song.make_lane(key);
	if (lane == nullptr) {
		return;
	}
	// One compound edit: the lane's nodes and its clip offset change together
	const EditGuard guard{ModelEdit::NodeKernel};
	lane->clip_offset = version->clip_offset;
	lane->absolute_nodes = version->absolute_nodes;
	lane->restore(version->version());
}

Shared<DocClipFields> ClipFieldRecords::live(const Song& song, const Key& key) {
	return song.clip_fields_version(ClipId{key});
}
void ClipFieldRecords::restore(Song& song, const Key& key, const Shared<Record>& version, const Noted& /*by*/) {
	DocClip* clip = song.resolveClip(ClipAddress{key});
	if (clip == nullptr || !version) {
		return;
	}
	DocClipFields back = *version;
	{
		// The render reads the fields only as the clip's view, but writes them on its tick: held until W4
		const EditGuard guard{ModelEdit::ClipRecord};
		std::swap(clip->fields, back);
	}
	// back, the fields as they were, is let go of outside the guard
	song.clip_changed(ClipId{key});
}

Shared<DocNoteRow> NoteRowRecords::live(const Song& song, const Key& key) {
	return song.note_row_version(key);
}
void NoteRowRecords::restore(Song& song, const Key& key, const Shared<Record>& version, const Noted& /*by*/) {
	if (!version) {
		(void)song.drop_note_row(key);
		return;
	}
	DocNoteRow* row = song.make_note_row(key, *version);
	if (row == nullptr) {
		return;
	}
	DocNoteRow back = version->version();
	{
		// One swap the render sees whole: the row's fields and its notes change together
		const EditGuard guard{ModelEdit::RowRecord};
		std::swap(*row, back);
	}
	// back, the row as it was, is let go of outside the guard
}

Shared<RowOrder> RowOrderRecords::live(const Song& song, const Key& key) {
	return song.row_order_version(ClipId{key});
}
void RowOrderRecords::restore(Song& song, const Key& key, const Shared<Record>& version, const Noted& /*by*/) {
	if (version) {
		song.reorder_rows(ClipId{key}, *version);
	}
}

Shared<FxChain> MasterChainRecord::live(const Song& song, const Key& /*key*/) {
	return song.master_effects.version();
}
void MasterChainRecord::restore(Song& song, const Key& /*key*/, Shared<Record> version, const Noted& by) {
	song.master_effects.restore(std::move(version), by);
}

Shared<TakeMark> TakeRecords::live(const Song& song, const Key& key) {
	return song.takes.version(key);
}
void TakeRecords::restore(Song& song, const Key& key, Shared<Record> version, const Noted& by) {
	song.takes.restore(key, std::move(version), by);
}

Shared<SessionMacros> SessionMacrosRecord::live(const Song& song, const Key& /*key*/) {
	return song.session_macros.version();
}
void SessionMacrosRecord::restore(Song& song, const Key& /*key*/, Shared<Record> version, const Noted& by) {
	song.session_macros.restore(std::move(version), by);
}

Shared<SongSettings> SongSettingsRecord::live(const Song& song, const Key& /*key*/) {
	return song.settings.version();
}
void SongSettingsRecord::restore(Song& song, const Key& /*key*/, Shared<Record> version, const Noted& by) {
	song.settings.restore(std::move(version), by);
}

Shared<MappingTable::Entries> MappingRecords::live(const Song& song, const Key& /*key*/) {
	return song.mappings.version();
}
void MappingRecords::restore(Song& song, const Key& /*key*/, Shared<Record> version, const Noted& by) {
	song.mappings.restore_version(std::move(version), by);
}

} // namespace deluge::project
