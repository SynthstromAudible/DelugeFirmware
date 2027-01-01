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

#include "project/song.h"

#include "project/capture_stores.h"
#include "project/chain_writer.h"
#include "project/clip_address.h"
#include "project/controller_mapping.h"
#include "project/doc_audio_clip.h"
#include "project/doc_clip.h"
#include "project/doc_clip_fields.h"
#include "project/doc_drum.h"
#include "project/doc_note_row.h"
#include "project/doc_output.h"
#include "project/edit_guard.h"
#include "project/fx_chain.h"
#include "project/instrument_slot.h"
#include "project/lane_access.h"
#include "project/lane_write_scope.h"
#include "project/note_address.h"
#include "project/param_address.h"
#include "project/param_automation.h"
#include "project/record_store.h"
#include "project/recorder.h"
#include "project/row_access.h"
#include "project/scale_settings.h"
#include "project/shared.h"
#include "project/slot_writer.h"
#include "project/topology/ids.h"
#include "project/unrecorded.h"

import std.compat;

namespace deluge::project {

Song::Song() = default;

uint64_t Song::nextIdentity() {
	static uint64_t last = 0;
	return ++last;
}

namespace {
/// Resolve a MIDI-CC lane within a tree-resident manager by IDENTITY. The address's id is the CC
/// number (the MIDIParamVector keys by cc); scan the manager's per-clip CC store for it. Identity, not index: a
/// newly-learned CC reorders the engine vector, so only cc is stable.
template <typename Manager>
auto* midiParamInManager(Manager* mgr, uint32_t cc) {
	using Lane = std::conditional_t<std::is_const_v<Manager>, const DocAutoParam, DocAutoParam>;
	if (mgr == nullptr) {
		return static_cast<Lane*>(nullptr);
	}
	for (auto& entry : mgr->midi_params) {
		if (entry.cc == cc) {
			return static_cast<Lane*>(&entry.param);
		}
	}
	return static_cast<Lane*>(nullptr);
}

/// Resolve @p address's lane within a tree-resident manager: engine params (cable depths included) and expression by
/// id, a MIDI CC by its number. nullptr when the manager or lane is not tree-resident.
template <typename Manager>
auto* laneInManager(Manager* mgr, const ParamAddress& address) {
	using Lane = std::conditional_t<std::is_const_v<Manager>, const DocAutoParam, DocAutoParam>;
	if (mgr == nullptr) {
		return static_cast<Lane*>(nullptr);
	}
	switch (address.space) {
	case ParamSpace::ENGINE:
		return static_cast<Lane*>(mgr->findEngineParam(address.id));
	case ParamSpace::EXPRESSION:
		return mgr->expression ? static_cast<Lane*>(mgr->expression->find(address.id)) : nullptr;
	case ParamSpace::MIDI_CC:
		return midiParamInManager(mgr, address.id.value);
	case ParamSpace::ARP:
		return mgr->arp ? static_cast<Lane*>(mgr->arp->find(address.id)) : nullptr;
	}
	return static_cast<Lane*>(nullptr);
}
} // namespace

DocAutoParam* Song::resolve_param(const ParamAddress& address, Recorder by) {
	DocAutoParam* lane = [&] -> DocAutoParam* {
		switch (address.owner.kind) {
		case OwnerId::Kind::SONG:
			return laneInManager(&master_params, address);
		case OwnerId::Kind::CLIP:
			return laneInManager(clip_params.writable(address.owner.id, by.sink<ClipParamRecords>(*this)), address);
		case OwnerId::Kind::INSTRUMENT:
		case OwnerId::Kind::DRUM:
			return laneInManager(
			    backed_params.writable(address.owner, address.clip_id, by.sink<BackedParamRecords>(*this)), address);
		case OwnerId::Kind::NOTE_ROW:
			return nullptr; // a melodic note row's lanes are held by its own expression set, not the tree
		}
		return nullptr;
	}();
	if (lane != nullptr) {
		note_lane_by(address, *lane, by.sink<ParamLaneRecords>(*this));
	}
	return lane;
}

const DocAutoParam* Song::read_lane(const ParamAddress& address) const {
	const LaneAccess& access = lane_access_.hook;
	return access.read != nullptr ? access.read(*this, address, access.context) : read_param(address);
}

DocAutoParam* Song::write_lane(const ParamAddress& address) {
	const LaneAccess& access = lane_access_.hook;
	return access.write != nullptr ? access.write(*this, address, access.context) : resolve_param(address, kUnrecorded);
}

DocAutoParam* Song::make_lane(const ParamAddress& address) {
	const LaneAccess& access = lane_access_.hook;
	if (access.make != nullptr) {
		return access.make(*this, address, access.context);
	}
	return access.write != nullptr ? access.write(*this, address, access.context) : resolve_param(address, kUnrecorded);
}

bool Song::drop_lane(const ParamAddress& address) {
	const LaneAccess& access = lane_access_.hook;
	if (access.drop != nullptr) {
		return access.drop(*this, address, access.context);
	}
	DocAutoParam* lane =
	    access.write != nullptr ? access.write(*this, address, access.context) : resolve_param(address, kUnrecorded);
	if (lane == nullptr) {
		return false;
	}
	const EditGuard guard{ModelEdit::NodeKernel};
	lane->clear_nodes();
	lane->clip_offset = 0;
	return true;
}

void Song::note_lane_as_is(const ParamAddress& address, Recorder by) const {
	note_lane_as_is_by(address, by.sink<ParamLaneRecords>(*this));
}

void Song::note_lane_as_is_by(const ParamAddress& address, const LaneNoted& noted) const {
	if (const DocAutoParam* lane = read_lane(address)) {
		note_lane_by(address, *lane, noted);
		return;
	}
	if (noted.note == nullptr) {
		return; // nothing to clear or strand: the lane it makes holds no value a step left
	}
	if (noted.wants != nullptr && !noted.wants(address, noted.context)) {
		return;
	}
	noted.note(address, Shared<DocAutoParam>{}, noted.context);
}

void Song::note_lane(const ParamAddress& address, const DocAutoParam& lane, Recorder by) const {
	note_lane_by(address, lane, by.sink<ParamLaneRecords>(*this));
}

void Song::note_lane_by(const ParamAddress& address, const DocAutoParam& lane, const LaneNoted& noted) const {
	if (noted.note != nullptr) {
		if (noted.wants != nullptr && !noted.wants(address, noted.context)) {
			return; // the transaction keeps nothing of it: no copy is made, and what plays it is not told
		}
		if (const LaneAccess& access = lane_access_.hook; access.noting != nullptr) {
			access.noting(*this, address, lane, access.context);
		}
		noted.note(address, Shared<DocAutoParam>::make(lane), noted.context);
	}
	else if (current_lane_write() == LaneWrite::Unrecorded) {
		note_lane_write(); // a user edit no step holds, its clip offset as much as its nodes: the history is cleared
	}
	else {
		note_unheld_record_edit(); // a lane an edit writes with no step's transaction open strands the steps that hold
		                           // it
	}
}

const DocNoteRow* Song::read_note_row(const NoteRowAddress& address) const {
	const DocClip* clip = resolveClip(ClipAddress{std::to_underlying(address.clip)});
	return clip != nullptr ? clip->find_row(address.row) : nullptr;
}

Shared<DocNoteRow> Song::note_row_version(const NoteRowAddress& address) const {
	const DocNoteRow* row = read_note_row(address);
	if (row == nullptr) {
		return {};
	}
	return Shared<DocNoteRow>::make(row->version());
}

Shared<DocClipFields> Song::clip_fields_version(ClipId clip) const {
	const DocClip* record = resolveClip(ClipAddress{std::to_underlying(clip)});
	return record != nullptr ? Shared<DocClipFields>::make(record->fields) : Shared<DocClipFields>{};
}

void Song::note_clip_fields(ClipId clip, Recorder by) const {
	note_clip_fields_by(clip, by.sink<ClipFieldRecords>(*this));
}

void Song::note_clip_fields_by(ClipId clip, const ClipFieldsNoted& noted) const {
	clip_changed(clip); // every write of a clip's fields is noted first, whatever records it
	if (noted.note != nullptr) {
		const uint32_t key = std::to_underlying(clip);
		if (noted.wants != nullptr && !noted.wants(key, noted.context)) {
			return; // the transaction keeps nothing of it: no copy is made
		}
		noted.note(key, clip_fields_version(clip), noted.context);
	}
	else if (current_lane_write() == LaneWrite::Unrecorded) {
		note_lane_write(); // a user edit no step holds: the history is cleared
	}
	else {
		note_unheld_record_edit(); // fields an edit writes with no step's transaction open strand the steps that hold
		                           // them
	}
}

Shared<SongKey> Song::song_key_version() const {
	return Shared<SongKey>::make(scale.song_key());
}

SongKeyWrite Song::write_song_key(Recorder by) {
	const SongKeyNoted noted = by.sink<ScaleRecord>(*this);
	if (noted.note != nullptr) {
		if (noted.wants == nullptr || noted.wants(std::monostate{}, noted.context)) {
			noted.note(std::monostate{}, song_key_version(), noted.context);
		}
	}
	else if (current_lane_write() == LaneWrite::Unrecorded) {
		note_lane_write(); // a user edit no step holds: the history is cleared
	}
	else {
		note_unheld_record_edit(); // a key an edit writes with no step's transaction open strands the steps that hold
		                           // it
	}
	return SongKeyWrite{scale};
}

DocClipFields* Song::write_clip_fields(ClipId clip, Recorder by) {
	return write_clip_fields_by(clip, by.sink<ClipFieldRecords>(*this));
}

DocClipFields* Song::write_clip_fields_by(ClipId clip, const ClipFieldsNoted& noted) {
	DocClip* record = resolveClip(ClipAddress{std::to_underlying(clip)});
	if (record == nullptr) {
		return nullptr;
	}
	note_clip_fields_by(clip, noted);
	return &record->fields;
}

DocNoteRow* Song::make_note_row(const NoteRowAddress& address, const DocNoteRow& version) {
	DocClip* clip = resolveClip(ClipAddress{std::to_underlying(address.clip)});
	if (clip == nullptr) {
		return nullptr;
	}
	if (DocNoteRow* row = clip->find_row(address.row)) {
		rows_changed(address.clip, address.row); // the restore writes it
		return row;
	}
	const RowAccess& access = row_access_.hook;
	DocNoteRow* made = access.make != nullptr ? access.make(*this, address, version, access.context) : nullptr;
	if (made != nullptr) {
		rows_changed(address.clip, std::nullopt);
	}
	return made;
}

bool Song::drop_note_row(const NoteRowAddress& address) {
	const RowAccess& access = row_access_.hook;
	const bool dropped = access.drop != nullptr && access.drop(*this, address, access.context);
	if (dropped) {
		rows_changed(address.clip, std::nullopt);
	}
	return dropped;
}

Shared<RowOrder> Song::row_order_version(ClipId clip) const {
	const RowAccess& access = row_access_.hook;
	if (access.order == nullptr) {
		return {};
	}
	std::optional<RowOrder> order = access.order(*this, clip, access.context);
	return order ? Shared<RowOrder>::make(std::move(*order)) : Shared<RowOrder>{};
}

void Song::note_row_order(ClipId clip, Recorder by) const {
	note_row_order_by(clip, by.sink<RowOrderRecords>(*this));
}

void Song::note_row_order_by(ClipId clip, const RowOrderNoted& noted) const {
	if (noted.note != nullptr) {
		const uint32_t key = std::to_underlying(clip);
		if (noted.wants != nullptr && !noted.wants(key, noted.context)) {
			return; // the transaction keeps nothing of it: no copy is made
		}
		const Shared<RowOrder> order = row_order_version(clip);
		if (order) {
			noted.note(key, order, noted.context);
		}
	}
	else if (orders_rows_by_pitch(clip)) {
		return; // a clip ordered by pitch: its rows' records hold their order
	}
	else if (current_lane_write() == LaneWrite::Unrecorded) {
		note_lane_write(); // a user edit no step holds: the history is cleared
	}
	else {
		note_unheld_record_edit(); // an order an edit changes with no step's transaction open strands the steps that
		                           // hold it
	}
}

void Song::reorder_rows(ClipId clip, const RowOrder& order) {
	const RowAccess& access = row_access_.hook;
	if (access.reorder == nullptr) {
		return;
	}
	access.reorder(*this, clip, order, access.context);
	rows_changed(clip, std::nullopt);
}

bool Song::orders_rows_by_pitch(ClipId clip) const {
	const RowAccess& access = row_access_.hook;
	return access.orders_by_pitch == nullptr || access.orders_by_pitch(*this, clip, access.context);
}

void Song::rows_changed(ClipId clip, std::optional<NoteRowId> row) const {
	const RowsChanged& changed = rows_changed_.hook;
	if (changed.changed != nullptr) {
		changed.changed(clip, row, changed.context);
	}
}

void Song::clip_changed(ClipId clip) const {
	const ClipChanged& changed = clip_changed_.hook;
	if (changed.changed != nullptr) {
		changed.changed(clip, changed.context);
	}
}

void Song::note_row(const DocNoteRow& row, Recorder by) const {
	note_row_by(row, by.sink<NoteRowRecords>(*this));
}

void Song::note_row_by(const DocNoteRow& row, const RowNoted& noted) const {
	rows_changed(row.clip, row.row_id);
	if (!row.row_id) {
		return; // a record no row is bound to: no step reaches it by an address
	}
	const NoteRowAddress address{.clip = row.clip, .row = *row.row_id};
	if (noted.note != nullptr) {
		if (noted.wants != nullptr && !noted.wants(address, noted.context)) {
			return; // the transaction keeps nothing of it: no version is made
		}
		noted.note(address, note_row_version(address), noted.context);
	}
	else if (current_lane_write() == LaneWrite::Unrecorded) {
		note_lane_write(); // a user edit no step holds: the history is cleared
	}
	else {
		note_unheld_record_edit(); // a row an edit writes with no step's transaction open strands the steps that hold
		                           // it
	}
}

void Song::note_row_as_is(const NoteRowAddress& address, Recorder by) const {
	note_row_as_is_by(address, by.sink<NoteRowRecords>(*this));
}

void Song::note_row_as_is_by(const NoteRowAddress& address, const RowNoted& noted) const {
	if (const DocNoteRow* row = read_note_row(address)) {
		note_row_by(*row, noted);
		return;
	}
	rows_changed(address.clip, std::nullopt); // a structure write makes or drops it
	if (noted.note == nullptr) {
		return; // nothing to strand: the row it makes holds nothing a step left
	}
	if (noted.wants != nullptr && !noted.wants(address, noted.context)) {
		return;
	}
	noted.note(address, Shared<DocNoteRow>{}, noted.context);
}

const DocAutoParam* Song::read_param(const ParamAddress& address) const {
	switch (address.owner.kind) {
	case OwnerId::Kind::SONG:
		return laneInManager(&master_params, address);
	case OwnerId::Kind::CLIP:
		return laneInManager(clip_params.find(address.owner.id), address);
	case OwnerId::Kind::INSTRUMENT:
	case OwnerId::Kind::DRUM:
		return laneInManager(backed_params.find(address.owner, address.clip_id), address);
	case OwnerId::Kind::NOTE_ROW:
		return nullptr;
	}
	return nullptr;
}

const InstrumentSlot* Song::resolveSlot(SlotAddress address) const {
	const std::optional<InstrumentSlot>* slot = nullptr;
	if (address.kind == SlotAddress::Kind::OUTPUT) {
		if (const DocOutput* output = output_structure.find(address.id)) {
			slot = &output->instrument.value();
		}
	}
	else if (const DocDrum* drum = drum_structure.find(address.id)) {
		slot = &drum->instrument.value();
	}
	return slot != nullptr && slot->has_value() ? &**slot : nullptr;
}

bool Song::slot_held(SlotAddress address) const {
	// A record of its own still shares its instrument part with a version a step holds: a write copies the part
	if (address.kind == SlotAddress::Kind::DRUM) {
		const DocDrum* drum = drum_structure.find(address.id);
		return drum_structure.held(address.id) || (drum != nullptr && !drum->instrument.version().unique());
	}
	const DocOutput* output = output_structure.find(address.id);
	return output_structure.held(address.id) || (output != nullptr && !output->instrument.version().unique());
}

std::optional<SlotWriter> Song::write_slot(SlotAddress address, Recorder by) {
	if (address.kind == SlotAddress::Kind::OUTPUT) {
		if (output_structure.find(address.id) == nullptr) {
			return std::nullopt;
		}
		RecordWriter<DocOutput> writer = output_structure.write(address.id, by.sink<OutputRecords>(*this));
		std::optional<InstrumentSlot>& slot = writer->instrument.write();
		return std::optional<SlotWriter>{std::in_place, std::move(writer), slot};
	}
	if (drum_structure.find(address.id) == nullptr) {
		return std::nullopt;
	}
	RecordWriter<DocDrum> writer = drum_structure.write(address.id, by.sink<DrumRecords>(*this));
	std::optional<InstrumentSlot>& slot = writer->instrument.write();
	return std::optional<SlotWriter>{std::in_place, std::move(writer), slot};
}

const std::vector<ControllerMapping>* Song::controls(ControlsAddress address) const {
	switch (address.kind) {
	case ControlsAddress::Kind::OUTPUT: {
		const DocOutput* output = output_structure.find(address.id);
		return output != nullptr ? &output->controls.value() : nullptr;
	}
	case ControlsAddress::Kind::DRUM: {
		const DocDrum* drum = drum_structure.find(address.id);
		return drum != nullptr ? &drum->controls.value() : nullptr;
	}
	case ControlsAddress::Kind::SONG:
		break;
	}
	return nullptr;
}

std::vector<ControllerMapping>* Song::write_controls(ControlsAddress address, Recorder by) {
	switch (address.kind) {
	case ControlsAddress::Kind::OUTPUT: {
		return output_structure.find(address.id) != nullptr
		           ? &output_structure.write(address.id, by.sink<OutputRecords>(*this))->controls.write()
				   : nullptr;
	}
	case ControlsAddress::Kind::DRUM: {
		return drum_structure.find(address.id) != nullptr
		           ? &drum_structure.write(address.id, by.sink<DrumRecords>(*this))->controls.write()
				   : nullptr;
	}
	case ControlsAddress::Kind::SONG:
		break;
	}
	return nullptr;
}

const FxChain* Song::resolveChain(ChainAddress address) const {
	if (address.kind == ChainAddress::Kind::SONG) {
		return master_effects.get();
	}
	const DocOutput* output = output_structure.find(address.id);
	return output != nullptr && output->effects ? &*output->effects : nullptr;
}

std::optional<ChainWriter> Song::write_chain(ChainAddress address, Recorder by) {
	if (address.kind == ChainAddress::Kind::SONG) {
		RecordWriter<FxChain> writer = master_effects.write(by.sink<MasterChainRecord>(*this));
		FxChain& chain = *writer;
		return std::optional<ChainWriter>{std::in_place, std::move(writer), chain};
	}
	const DocOutput* output = output_structure.find(address.id);
	if (output == nullptr || !output->effects) {
		return std::nullopt;
	}
	RecordWriter<DocOutput> writer = output_structure.write(address.id, by.sink<OutputRecords>(*this));
	std::optional<FxChain>& effects = writer->effects.write();
	if (!effects) {
		return std::nullopt;
	}
	FxChain& chain = *effects;
	return std::optional<ChainWriter>{std::in_place, std::move(writer), chain};
}

// A clip's structural record is tree-resident by its durable id (clip_structure), always set at construction, so
// there is no transient session-keyed store.
DocClip* Song::resolveClip(const ClipAddress& address) {
	return clip_structure.find(address.clip_id);
}

const DocClip* Song::resolveClip(const ClipAddress& address) const {
	return clip_structure.find(address.clip_id);
}

DocClip& Song::getOrCreateDocClip(const ClipAddress& address) {
	return clip_structure.getOrCreate(address.clip_id);
}

void Song::removeDocClip(const ClipAddress& address) {
	clip_structure.remove(address.clip_id);
}

// The AudioClip's descriptor record is tree-resident by its durable id, in a store separate from clip_structure
// (DocClip is shared with InstrumentClip; DocAudioClip is AudioClip-only).

RecordWriter<DocAudioClip> Song::write_audio_clip(const ClipAddress& address, Recorder by) {
	clip_changed(ClipId{address.clip_id});
	return audio_clip_structure.write(address.clip_id, by.sink<AudioClipRecords>(*this));
}

void Song::remove_audio_clip(const ClipAddress& address, Recorder by) {
	audio_clip_structure.remove(address.clip_id, by.sink<AudioClipRecords>(*this));
}

} // namespace deluge::project
