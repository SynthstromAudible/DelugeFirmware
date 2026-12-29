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
#include "model/edits/write_recorder.h"
#include "project/version_capture.h"

#include "base/error.h"
#include "definitions_cxx.hpp"

#include "model/clip/clip.h"
#include "model/edits/structure_write.h"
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

/// @return The address of @p cc's lane in @p clip.
project::ParamAddress cc_lane(const project::ParamAddress& clip, uint8_t cc) {
	return {.owner = clip.owner, .space = project::ParamSpace::MIDI_CC, .id = {cc}};
}

/// Move @p from's lane content to @p to in @p ccs's clip; what @p to held is the step's to give back.
Error move_lane(::Song& song, const bridge::MidiCcs& ccs, uint8_t from, uint8_t to) {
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
	if (listed_kind(to) && !holds(list, to)) {
		insert(list, to, {});
		ccs.collection->takeListAdditions();
	}
	const std::optional<bridge::LaneTarget> in = lane_for(song, ccs, to);
	if (!in) {
		return Error::INSUFFICIENT_RAM;
	}
	automation::swap_state(*in, &carried);
	return Error::NONE;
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
	modulation::markStructureChanged(song, key_of(ccs->clip), modulation::StructureKind::Ccs);
	// The lane's content goes in next, through the collection, and an undo's later lanes resolve through it: it
	// follows now, not at the revert's publish
	modulation::followStructureNow(song, key_of(ccs->clip), modulation::StructureKind::Ccs);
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
	modulation::markStructureChanged(song, key_of(ccs->clip), modulation::StructureKind::Ccs);
	modulation::followStructureNow(song, key_of(ccs->clip), modulation::StructureKind::Ccs);
	return true;
}

bool ensure(::Song& song, const project::ParamAddress& owner, uint8_t cc, Record record) {
	const std::optional<bridge::MidiCcs> ccs = bridge::midi_ccs_at(song, owner);
	if (!ccs) {
		return false;
	}
	if (ccs->collection->domMidi() == nullptr) {
		model_log::info("the MIDI clip's CC collection reads no model list: CC edit refused"_f); // a missed bind
		return false;
	}
	std::vector<project::DocMidiParam>& list = *ccs->collection->domMidi();
	if (holds(list, cc)) {
		// Listed already, perhaps by an edit in this job the publish has not followed yet: the caller's lane must
		// be in the collection now
		ccs->collection->takeListAdditions();
		return false;
	}
	const project::ParamAddress lane = cc_lane(ccs->clip, cc);
	if (record == Record::Yes) {
		// Held against the clip, not a track's address: an undo finds the clip whichever clip is active by then
		(void)in_structure_step(song, [&] {
			// A CC is its lane alone: its pair holds it, absent before, and no manager pair holds the list
			const project::ParamStoresShield sets{song.project};
			song.project.note_lane_as_is(lane, deluge::edits::recorder());
			insert(list, cc, {});
			return StructureWrite{.changed = true};
		});
	}
	else {
		insert(list, cc, {});
	}
	modulation::markStructureChanged(song, key_of(ccs->clip), modulation::StructureKind::Ccs);
	// The write that made it finds its lane now; the publish's follow takes whatever else changed
	ccs->collection->takeListAdditions();
	return true;
}

Error rekey(::Song& song, const project::ParamAddress& owner, uint8_t from, uint8_t to) {
	const std::optional<bridge::MidiCcs> ccs = bridge::midi_ccs_at(song, owner);
	if (!ccs || ccs->collection->domMidi() == nullptr || from == to) {
		return Error::NONE;
	}
	const Error error = in_structure_step(song, [&] {
		const project::ParamStoresShield sets{song.project}; // both lanes' pairs hold the move, as ensure()'s does
		song.project.note_lane_as_is(cc_lane(ccs->clip, from), deluge::edits::recorder());
		song.project.note_lane_as_is(cc_lane(ccs->clip, to), deluge::edits::recorder());
		const Error moved = move_lane(song, *ccs, from, to);
		return StructureWrite{.error = moved, .changed = moved == Error::NONE};
	});
	modulation::markStructureChanged(song, key_of(ccs->clip), modulation::StructureKind::Ccs);
	return error;
}

} // namespace deluge::edits::midi_ccs
