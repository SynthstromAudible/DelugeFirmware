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

#include "model/edits/edit_midi_cc.h"
#include "model/project_bridge/param_stack.h"
#include "model/song/song.h"
#include "modulation/midi/midi_param_collection.h"
#include "modulation/midi/midi_param_vector.h"
#include "modulation/params/structure_follow.h"
#include "project/edit_guard.h"
#include "project/owner_key.h"

#include <algorithm>
#include <utility>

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
	project::EditGuard guard{project::ModelEdit::PARAM_STORE};
	ccs.insert(place_of(ccs, cc), Entry{.cc = cc, .param = std::move(lane)});
}

/// @p cc out of @p ccs, its lane returned.
project::DocAutoParam take(std::vector<Entry>& ccs, uint8_t cc) {
	const auto at = place_of(ccs, cc);
	project::EditGuard guard{project::ModelEdit::PARAM_STORE};
	project::DocAutoParam lane = std::move(at->param);
	ccs.erase(at);
	return lane;
}

project::OwnerKey key_of(const project::ParamAddress& clip) {
	return project::OwnerKey::of(clip);
}

} // namespace

std::optional<Store> store_at(::Song& song, const project::ParamAddress& owner) {
	// The list the clip's collection reads: never a slot found by key apart from the collection. A MIDI clip's
	// collection is bound to its slot when the clip is made (bridge::bind_to_tree), so one reading none has no list to
	// edit.
	const std::optional<bridge::MidiCcs> ccs = bridge::midi_ccs_at(song, owner);
	if (!ccs || ccs->collection->domMidi() == nullptr) {
		return std::nullopt;
	}
	return Store{*ccs->collection->domMidi()};
}

std::span<const project::DocMidiParam> list_at(::Song& song, const project::ParamAddress& owner) {
	const std::optional<Store> store = store_at(song, owner);
	return store ? std::span<const project::DocMidiParam>{store->ccs} : std::span<const project::DocMidiParam>{};
}

std::optional<CcEdit> ensure(Store store, uint8_t cc) {
	if (holds(store.ccs, cc)) {
		return std::nullopt;
	}
	insert(store.ccs, cc, {});
	return CcEdit{.op = CcEdit::Op::Add, .cc = cc, .lane = {}};
}

std::optional<CcEdit> remove(Store store, uint8_t cc) {
	if (!holds(store.ccs, cc)) {
		return std::nullopt;
	}
	(void)take(store.ccs, cc);
	return CcEdit{.op = CcEdit::Op::Remove, .cc = cc, .lane = {}};
}

void apply(Store store, CcEdit& edit, TimeType time) {
	// Whether the CC is in the list at @p time's side of the edit
	const bool present = (edit.op == CcEdit::Op::Add) == (time == AFTER);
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
	if (!ccs || ccs->collection->domMidi() == nullptr) {
		return std::nullopt;
	}
	std::optional<CcEdit> made = ensure(Store{*ccs->collection->domMidi()}, cc);
	if (!made) {
		ccs->collection->takeListAdditions(); // listed already: the collection holds it too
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

void apply(::Song& song, const project::ParamAddress& owner, CcEdit& edit, TimeType time) {
	const std::optional<bridge::MidiCcs> ccs = bridge::midi_ccs_at(song, owner);
	if (!ccs || ccs->collection->domMidi() == nullptr) {
		return;
	}
	apply(Store{*ccs->collection->domMidi()}, edit, time);
	modulation::markStructureChanged(song, key_of(ccs->clip), modulation::StructureKind::Ccs);
	// The consequences an undo or redo reverts after this one (a write to the CC's lane) resolve their lanes through
	// the collection: it follows now, not at the revert's publish
	modulation::followStructureNow(song, key_of(ccs->clip), modulation::StructureKind::Ccs);
}

} // namespace deluge::edits::midi_ccs
