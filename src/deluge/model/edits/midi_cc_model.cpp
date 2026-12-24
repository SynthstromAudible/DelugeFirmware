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

#include "model/edits/midi_cc_model.h"
#include "project/version_capture.h"

#include "base/error.h"
#include "definitions_cxx.hpp"

#include "model/clip/clip.h"
#include "model/edits/edit_midi_cc.h"
#include "model/instrument/midi_instrument.h"
#include "model/model_log.h"
#include "model/project_bridge/lane_target.h"
#include "model/project_bridge/param_stack.h"
#include "model/song/song.h"
#include "modulation/automation/auto_param.h"
#include "modulation/automation/lane_ops.h"
#include "modulation/midi/midi_param_collection.h"
#include "modulation/midi/midi_param_vector.h"
#include "modulation/params/structure_follow.h"
#include "project/edit_guard.h"
#include "project/owner_key.h"
#include "project/param_address.h"
#include "project/param_automation.h"

import std.compat;

using namespace deluge::log::literals;
using deluge::model::model_log;

namespace deluge::edits::midi_ccs {

namespace {

using Entry = project::DocMidiParam;

/// Where @p cc sits in @p ccs, or where it would go.
std::vector<Entry>::iterator place_of(std::vector<Entry>& ccs, uint8_t cc) {
	return std::ranges::lower_bound(ccs, cc, {}, &Entry::cc);
}

bool holds(std::vector<Entry>& ccs, uint8_t cc) {
	const auto at = place_of(ccs, cc);
	return at != ccs.end() && at->cc == cc;
}

/// @p cc into @p ccs in its sorted place with @p lane. The capacity is reserved first, outside the section: the render
/// resolves a CC's lane by scanning the list, so the section holds only the insert.
void insert(std::vector<Entry>& ccs, uint8_t cc, project::DocAutoParam lane) {
	ccs.reserve(std::max(ccs.size() + 1, kMaxNumMIDIParams));
	const project::EditGuard guard{project::ModelEdit::ParamStore};
	ccs.insert(place_of(ccs, cc), Entry{.cc = cc, .param = std::move(lane)});
}

/// @p cc out of @p ccs, its lane returned.
project::DocAutoParam take(std::vector<Entry>& ccs, uint8_t cc) {
	const auto at = place_of(ccs, cc);
	const project::EditGuard guard{project::ModelEdit::ParamStore};
	project::DocAutoParam lane = std::move(at->param);
	ccs.erase(at);
	return lane;
}

project::OwnerKey key_of(const project::ParamAddress& clip) {
	return project::OwnerKey::of(clip);
}

/// Whether @p cc is a CC lane of the list (else an expression key: bend, aftertouch, the Y axis).
bool listed_kind(uint8_t cc) {
	return cc < CC_NUMBER_PITCH_BEND;
}

/// The lane @p cc names in @p ccs's clip, unaddressed: a listed CC's (held already) or an expression key's (made). The
/// move tells the view nothing, as the stack legacy's move was made with did not.
std::optional<bridge::LaneTarget> lane_for(::Song& song, const bridge::MidiCcs& ccs, uint8_t cc) {
	::Clip* clip = song.clipForId(ccs.clip.owner.id);
	if (clip == nullptr || clip->output == nullptr || clip->output->type != OutputType::MIDI_OUT) {
		return std::nullopt;
	}
	std::optional<bridge::LaneTarget> lane =
	    static_cast<MIDIInstrument*>(clip->output)->learnedLaneFor(song, key_of(ccs.clip), cc, !listed_kind(cc));
	if (!lane || lane->auto_param == nullptr) {
		return std::nullopt;
	}
	lane->address.reset();
	return lane;
}

/// Move @p from's lane content to @p to in @p ccs's clip, keeping what @p to held in @p edit: the move a Rekey makes,
/// and its redo.
Error move_lane(::Song& song, const bridge::MidiCcs& ccs, uint8_t from, uint8_t to, CcEdit& edit) {
	std::vector<project::DocMidiParam>& list = *ccs.collection->domMidi();
	const std::optional<bridge::LaneTarget> out = lane_for(song, ccs, from);
	if (!out) {
		return Error::NONE;
	}
	AutoParamState carried;
	automation::swap_state(*out, &carried);
	if (listed_kind(from)) {
		(void)take(list, from); // left empty: the CC leaves the clip
		ccs.collection->followList();
	}
	else {
		project::set_base(*bridge::doc_of(*out), 0,
		                  0); // the expression key's store slot (baseline 0), its persisted source
	}
	edit.to_listed = listed_kind(to) && holds(list, to);
	if (listed_kind(to) && !edit.to_listed) {
		insert(list, to, {});
		ccs.collection->takeListAdditions();
	}
	const std::optional<bridge::LaneTarget> in = lane_for(song, ccs, to);
	if (!in) {
		return Error::INSUFFICIENT_RAM;
	}
	automation::swap_state(*in, &carried);
	edit.lane.clip_offset = carried.clip_offset;
	edit.lane.restore(std::move(carried.version));
	edit.played = carried.value;
	return Error::NONE;
}

/// Undo move_lane(): @p to gets back what it held, and @p from its content.
void unmove_lane(::Song& song, const bridge::MidiCcs& ccs, CcEdit& edit) {
	std::vector<project::DocMidiParam>& list = *ccs.collection->domMidi();
	const std::optional<bridge::LaneTarget> in = lane_for(song, ccs, edit.to);
	if (!in) {
		return;
	}
	AutoParamState carried;
	carried.version = edit.lane.version();
	carried.clip_offset = edit.lane.clip_offset;
	carried.value = edit.played;
	edit.lane = {};
	edit.played = 0;
	automation::swap_state(*in, &carried); // carried: the content the move brought
	if (listed_kind(edit.to) && !edit.to_listed) {
		(void)take(list, edit.to);
		ccs.collection->followList();
	}
	if (listed_kind(edit.cc) && !holds(list, edit.cc)) {
		insert(list, edit.cc, {});
		ccs.collection->takeListAdditions();
	}
	if (const std::optional<bridge::LaneTarget> out = lane_for(song, ccs, edit.cc)) {
		automation::swap_state(*out, &carried);
	}
}

} // namespace

std::optional<Store> store_at(::Song& song, const project::ParamAddress& owner) {
	// The list the clip's collection reads: never a slot found by key apart from the collection. A MIDI clip's
	// collection is bound to its slot when the clip is made (bridge::bind_to_tree), so one reading none has no list to
	// edit.
	const std::optional<bridge::MidiCcs> ccs = bridge::midi_ccs_at(song, owner);
	if (!ccs) {
		return std::nullopt;
	}
	if (ccs->collection->domMidi() == nullptr) {
		model_log::info("the MIDI clip's CC collection reads no model list: CC edit refused"_f); // a missed bind
		return std::nullopt;
	}
	return Store{*ccs->collection->domMidi()};
}

std::span<const project::DocMidiParam> list_at(::Song& song, const project::ParamAddress& owner) {
	const std::optional<Store> store = store_at(song, owner);
	return store ? std::span<const project::DocMidiParam>{store->ccs} : std::span<const project::DocMidiParam>{};
}

bool make_lane(::Song& song, const project::ParamAddress& lane) {
	const auto cc = static_cast<uint8_t>(lane.id.value);
	const std::optional<bridge::MidiCcs> ccs = bridge::midi_ccs_at(song, lane);
	if (lane.space != project::ParamSpace::MIDI_CC || !listed_kind(cc) || !ccs
	    || ccs->collection->domMidi() == nullptr) {
		return false;
	}
	std::vector<project::DocMidiParam>& list = *ccs->collection->domMidi();
	if (holds(list, cc)) {
		return true;
	}
	insert(list, cc, {});
	ccs->collection->takeListAdditions();
	modulation::markStructureChanged(song, key_of(ccs->clip), modulation::StructureKind::Ccs);
	return true;
}

bool drop_lane(::Song& song, const project::ParamAddress& lane) {
	const auto cc = static_cast<uint8_t>(lane.id.value);
	const std::optional<bridge::MidiCcs> ccs = bridge::midi_ccs_at(song, lane);
	if (lane.space != project::ParamSpace::MIDI_CC || !listed_kind(cc) || !ccs
	    || ccs->collection->domMidi() == nullptr) {
		return false;
	}
	std::vector<project::DocMidiParam>& list = *ccs->collection->domMidi();
	if (!holds(list, cc)) {
		return false;
	}
	(void)take(list, cc);
	ccs->collection->followList();
	modulation::markStructureChanged(song, key_of(ccs->clip), modulation::StructureKind::Ccs);
	return true;
}

std::optional<CcEdit> ensure(Store store, uint8_t cc) {
	if (holds(store.ccs, cc)) {
		return std::nullopt;
	}
	insert(store.ccs, cc, {});
	return CcEdit{.op = CcEdit::Op::Add, .cc = cc, .lane = {}};
}

void apply(Store store, CcEdit& edit, TimeType time) {
	if (edit.op == CcEdit::Op::Rekey) {
		return; // a lane move: the song form's
	}
	// An Add's CC is in the list after it and out before it
	const bool present = time == AFTER;
	if (present && !holds(store.ccs, edit.cc)) {
		insert(store.ccs, edit.cc, std::move(edit.lane));
		edit.lane = {};
	}
	else if (!present && holds(store.ccs, edit.cc)) {
		edit.lane = take(store.ccs, edit.cc);
	}
}

std::optional<CcEdit> ensure(::Song& song, const project::ParamAddress& owner, uint8_t cc, Record record) {
	const std::optional<bridge::MidiCcs> ccs = bridge::midi_ccs_at(song, owner);
	if (!ccs) {
		return std::nullopt;
	}
	if (ccs->collection->domMidi() == nullptr) {
		model_log::info("the MIDI clip's CC collection reads no model list: CC edit refused"_f); // a missed bind
		return std::nullopt;
	}
	std::optional<CcEdit> made = ensure(Store{*ccs->collection->domMidi()}, cc);
	if (!made) {
		// Listed already, perhaps by an edit in this job the publish has not followed yet: the caller's lane must
		// be in the collection now
		ccs->collection->takeListAdditions();
		return std::nullopt;
	}
	// Recorded against the clip, not a track's address: an undo finds the clip whichever clip is active by then
	if (record == Record::Yes) {
		recordCcEdit(ccs->clip, *made);
	}
	modulation::markStructureChanged(song, key_of(ccs->clip), modulation::StructureKind::Ccs);
	// The write that made it finds its lane now; the publish's follow takes whatever else changed
	ccs->collection->takeListAdditions();
	return made;
}

Error rekey(::Song& song, const project::ParamAddress& owner, uint8_t from, uint8_t to) {
	const std::optional<bridge::MidiCcs> ccs = bridge::midi_ccs_at(song, owner);
	if (!ccs || ccs->collection->domMidi() == nullptr || from == to) {
		return Error::NONE;
	}
	CcEdit edit{.op = CcEdit::Op::Rekey, .cc = from, .to = to};
	Error error = Error::NONE;
	{
		// The edit's record holds both lanes it moves: no frame around it notes them as well
		const project::VersionCapture own{song.project, project::VersionCapture::Keeps::Nothing};
		error = move_lane(song, *ccs, from, to, edit);
	}
	if (error == Error::NONE) {
		recordCcEdit(ccs->clip, std::move(edit));
	}
	modulation::markStructureChanged(song, key_of(ccs->clip), modulation::StructureKind::Ccs);
	return error;
}

void apply(::Song& song, const project::ParamAddress& owner, CcEdit& edit, TimeType time) {
	const std::optional<bridge::MidiCcs> ccs = bridge::midi_ccs_at(song, owner);
	if (!ccs || ccs->collection->domMidi() == nullptr) {
		return;
	}
	if (edit.op == CcEdit::Op::Rekey) {
		modulation::followStructureNow(song, key_of(ccs->clip), modulation::StructureKind::Ccs);
		if (time == AFTER) {
			(void)move_lane(song, *ccs, edit.cc, edit.to, edit);
		}
		else {
			unmove_lane(song, *ccs, edit);
		}
		modulation::markStructureChanged(song, key_of(ccs->clip), modulation::StructureKind::Ccs);
		return;
	}
	apply(Store{*ccs->collection->domMidi()}, edit, time);
	modulation::markStructureChanged(song, key_of(ccs->clip), modulation::StructureKind::Ccs);
	// The consequences an undo or redo reverts after this one (a write to the CC's lane) resolve their lanes through
	// the collection: it follows now, not at the revert's publish
	modulation::followStructureNow(song, key_of(ccs->clip), modulation::StructureKind::Ccs);
}

} // namespace deluge::edits::midi_ccs
