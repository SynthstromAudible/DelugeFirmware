#include "model/edits/cable_model.h"

#include "definitions_cxx.hpp"
#include "instruments/classic/cable_records.h"
#include "instruments/classic/mod_matrix.h"
#include "model/project_bridge/param_ids.h"
#include "model/project_bridge/param_stack.h"
#include "model/project_bridge/patch_cable_words.h"
#include "model/song/song.h"
#include "modulation/params/lane_publication.h"
#include "modulation/params/structure_follow.h"
#include "modulation/patch/patch_cable.h"
#include "modulation/patch/patch_cable_set.h"
#include "project/edit_guard.h"
#include "project/owner_key.h"
#include "project/param_address.h"
#include "project/param_automation.h"
#include "synth/modulation/cable.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <utility>
#include <vector>

namespace deluge::edits::cables {

namespace {

using instruments::classic::CableDelta;
using instruments::classic::CableRecords;
using instruments::classic::CableSide;

project::DocCable doc_of(const synth::CableRecord& record) {
	return {.depth = {static_cast<uint32_t>(PatchCableSet::getParamId(record.target, record.source))},
	        .polarity = static_cast<uint8_t>(record.polarity)};
}

synth::CableRecord record_of(const project::DocCable& cable) {
	synth::CableTarget target;
	PatchSource source;
	PatchCableSet::dissectParamId(cable.depth.value, &target, &source);
	return {source, target, static_cast<synth::CablePolarity>(cable.polarity)};
}

/// The depth lane's id of @p cable, as the depth store keys it.
plugin::ParamId lane_id(const synth::CableRecord& cable) {
	return bridge::cable_depth(cable.source, cable.target);
}

std::vector<project::DocCableDepth>::iterator lane_in(Store store, const synth::CableRecord& cable) {
	return std::ranges::find(store.depths, lane_id(cable), &project::DocCableDepth::depth);
}

/// Take @p cable's depth lane out of @p store (empty when it has none).
project::DocAutoParam take_lane(Store store, const synth::CableRecord& cable) {
	project::DocAutoParam lane;
	if (const auto found = lane_in(store, cable); found != store.depths.end()) {
		lane = std::move(found->amount);
		store.depths.erase(found);
	}
	return lane;
}

/// Give @p cable the depth lane @p lane in @p store, replacing any it has.
void put_lane(Store store, const synth::CableRecord& cable, project::DocAutoParam lane) {
	if (const auto found = lane_in(store, cable); found != store.depths.end()) {
		found->amount = std::move(lane);
		return;
	}
	store.depths.push_back({.depth = lane_id(cable), .amount = std::move(lane)});
}

/// Finish @p delta from the store as the edit left it: the list after, and the edited cable's place in it.
CableEdit finish(Store store, CableDelta delta, project::DocAutoParam lane = {}) {
	delta.records_after = records_of(store.cables);
	const synth::CableRecord& edited = delta.op == CableDelta::Op::Remove ? delta.before : delta.after;
	if (const std::optional<size_t> i = delta.records_after.find(edited.source, edited.target)) {
		delta.index = static_cast<uint8_t>(*i);
	}
	return {std::move(delta), std::move(lane)};
}

project::DocAutoParam empty_lane() {
	return {};
}

} // namespace

std::optional<Store> store_at(::Song& song, const project::ParamAddress& owner) {
	// The list the sound's set reads: the model's slot once the set is bound, its own before. Never a slot found by key
	// apart from the set, which may not be the one it reads.
	const std::optional<bridge::SoundCables> cables = bridge::sound_cables_at(song, owner);
	if (!cables) {
		return std::nullopt;
	}
	return Store{cables->set->cableListForEdit(), cables->set->depthsForEdit()};
}

CableRecords records_of(std::span<const project::DocCable> cables) {
	CableRecords records;
	for (const project::DocCable& cable : cables) {
		(void)records.append(record_of(cable));
	}
	return records;
}

std::span<const project::DocCable> list_at(::Song& song, const project::ParamAddress& owner) {
	const std::optional<Store> store = store_at(song, owner);
	return store ? std::span<const project::DocCable>{store->cables} : std::span<const project::DocCable>{};
}

std::optional<size_t> index_in(std::span<const project::DocCable> cables, PatchSource source,
                               synth::CableTarget target) {
	return records_of(cables).find(source, target);
}

std::optional<size_t> index_of_depth(std::span<const project::DocCable> cables, plugin::ParamId depth) {
	const uint32_t word = bridge::cableWordOf(depth);
	const auto found =
	    std::ranges::find(cables, word, [](const project::DocCable& cable) { return cable.depth.value; });
	if (found == cables.end()) {
		return std::nullopt;
	}
	return static_cast<size_t>(found - cables.begin());
}

std::optional<CableEdit> add(Store store, synth::CableRecord cable) {
	std::optional<CableDelta> delta = instruments::classic::begin_add(records_of(store.cables), cable);
	if (!delta) {
		return std::nullopt;
	}
	{
		project::EditGuard guard{project::ModelEdit::PARAM_STORE};
		store.cables.reserve(kMaxNumPatchCables);
		store.cables.push_back(doc_of(cable)); // an add appends: edit order
		put_lane(store, cable, empty_lane());  // a new cable's depth starts at 0
	}
	return finish(store, std::move(*delta));
}

std::optional<CableEdit> remove(Store store, size_t index) {
	std::optional<CableDelta> delta = instruments::classic::begin_remove(records_of(store.cables), index);
	if (!delta) {
		return std::nullopt;
	}
	project::DocAutoParam lane;
	{
		project::EditGuard guard{project::ModelEdit::PARAM_STORE};
		lane = take_lane(store, delta->before);
		store.cables.erase(store.cables.begin() + static_cast<std::ptrdiff_t>(index)); // in place
	}
	return finish(store, std::move(*delta), std::move(lane));
}

std::optional<CableEdit> set_polarity(Store store, size_t index, synth::CablePolarity polarity) {
	std::optional<CableDelta> delta =
	    instruments::classic::begin_set_polarity(records_of(store.cables), index, polarity);
	if (!delta) {
		return std::nullopt;
	}
	{
		project::EditGuard guard{project::ModelEdit::PARAM_STORE};
		store.cables[index].polarity = static_cast<uint8_t>(polarity);
	}
	return finish(store, std::move(*delta));
}

std::optional<CableEdit> reroute(Store store, size_t index, synth::CableTarget target) {
	std::optional<CableDelta> delta = instruments::classic::begin_reroute(records_of(store.cables), index, target);
	if (!delta) {
		return std::nullopt;
	}
	{
		project::EditGuard guard{project::ModelEdit::PARAM_STORE};
		project::DocAutoParam lane = take_lane(store, delta->before); // the depth moves with the cable
		put_lane(store, delta->after, std::move(lane));
		store.cables[index] = doc_of(delta->after);
	}
	return finish(store, std::move(*delta));
}

std::optional<CableEdit> ensure(Store store, PatchSource source, synth::CableTarget target) {
	if (!instruments::classic::needs_cable(records_of(store.cables), source, target)) {
		return std::nullopt;
	}
	return add(store, {source, target, static_cast<synth::CablePolarity>(PatchCable::getDefaultPolarity(source))});
}

std::optional<CableEdit> settle(Store store, size_t index, bool holds_something, bool clip_active) {
	if (index >= store.cables.size() || !instruments::classic::settles(holds_something, clip_active)) {
		return std::nullopt;
	}
	return remove(store, index);
}

void apply(Store store, CableEdit& edit, TimeType time) {
	const CableDelta& delta = edit.delta;
	const CableSide side = time == AFTER ? CableSide::After : CableSide::Before;
	const CableRecords& to = side == CableSide::After ? delta.records_after : delta.records_before;
	// A rerouted cable changes identity across the edit, so its depth is carried from one identity to the other; an
	// added or removed one takes its depth with it while it is out of the clip.
	const synth::CableRecord& leaving = side == CableSide::After ? delta.before : delta.after;
	const synth::CableRecord& arriving = side == CableSide::After ? delta.after : delta.before;
	const bool carries = delta.op == CableDelta::Op::Reroute || !delta.present_at(side);
	const bool restores =
	    delta.op == CableDelta::Op::Reroute || (delta.present_at(side) && delta.op != CableDelta::Op::SetPolarity);
	const CableRecords from = records_of(store.cables); // worked out before the render is held off
	project::EditGuard guard{project::ModelEdit::PARAM_STORE};
	if (carries) {
		const synth::CableRecord& out = delta.op == CableDelta::Op::Reroute ? leaving : delta.cable();
		if (lane_in(store, out) != store.depths.end()) {
			edit.lane = take_lane(store, out);
		}
	}
	// Every cable the list loses loses its lane; every cable it gains starts empty, unless it is the one coming back,
	// whose lane moves back in (the next undo or redo takes it out again).
	for (const synth::CableRecord& cable : from.records()) {
		if (!to.find(cable.source, cable.target)) {
			(void)take_lane(store, cable);
		}
	}
	const synth::CableRecord& back = delta.op == CableDelta::Op::Reroute ? arriving : delta.cable();
	for (const synth::CableRecord& cable : to.records()) {
		if (from.find(cable.source, cable.target)) {
			continue;
		}
		const bool returning = restores && cable.source == back.source && cable.target == back.target;
		put_lane(store, cable, returning ? std::move(edit.lane) : empty_lane());
	}
	store.cables.clear(); // within the reserved capacity
	store.cables.reserve(kMaxNumPatchCables);
	for (const synth::CableRecord& cable : to.records()) {
		store.cables.push_back(doc_of(cable));
	}
}

Affected affected(const CableEdit& edit) {
	Affected params{.param = edit.delta.cable().target.param_index()};
	if (edit.delta.op == CableDelta::Op::Reroute) {
		params.also = edit.delta.after.target.param_index();
	}
	return params;
}

void mark_changed(::Song& song, const project::ParamAddress& owner, const CableEdit& edit) {
	const Affected params = affected(edit);
	modulation::markStructureChanged(song, project::OwnerKey::of(owner), modulation::StructureKind::Cables,
	                                 params.param);
	if (params.also) {
		modulation::markStructureChanged(song, project::OwnerKey::of(owner), modulation::StructureKind::Cables,
		                                 *params.also);
	}
}

namespace {
/// Run @p edit on the store at @p owner, and mark the owner's cables changed when it edits.
template <typename Edit>
std::optional<CableEdit> at_owner(::Song& song, const project::ParamAddress& owner, Edit&& edit) {
	const std::optional<Store> store = store_at(song, owner);
	if (!store) {
		return std::nullopt;
	}
	std::optional<CableEdit> done = std::forward<Edit>(edit)(*store);
	if (done) {
		mark_changed(song, owner, *done);
	}
	return done;
}
} // namespace

std::optional<CableEdit> add(::Song& song, const project::ParamAddress& owner, synth::CableRecord cable) {
	return at_owner(song, owner, [&](Store store) { return add(store, cable); });
}

std::optional<CableEdit> remove(::Song& song, const project::ParamAddress& owner, size_t index) {
	return at_owner(song, owner, [&](Store store) { return remove(store, index); });
}

std::optional<CableEdit> set_polarity(::Song& song, const project::ParamAddress& owner, size_t index,
                                      synth::CablePolarity polarity) {
	return at_owner(song, owner, [&](Store store) { return set_polarity(store, index, polarity); });
}

std::optional<CableEdit> reroute(::Song& song, const project::ParamAddress& owner, size_t index,
                                 synth::CableTarget target) {
	return at_owner(song, owner, [&](Store store) { return reroute(store, index, target); });
}

std::optional<CableEdit> ensure(::Song& song, const project::ParamAddress& owner, PatchSource source,
                                synth::CableTarget target) {
	return at_owner(song, owner, [&](Store store) { return ensure(store, source, target); });
}

std::optional<CableEdit> settle(::Song& song, const project::ParamAddress& owner, size_t index, bool holds_something,
                                bool clip_active) {
	return at_owner(song, owner, [&](Store store) { return settle(store, index, holds_something, clip_active); });
}

void apply(::Song& song, const project::ParamAddress& owner, CableEdit& edit, TimeType time) {
	if (const std::optional<Store> store = store_at(song, owner)) {
		apply(*store, edit, time);
		mark_changed(song, owner, edit);
		// The consequences an undo or redo reverts after this one (a write to the cable's depth) resolve their lanes
		// through the set: it follows now, not at the revert's publish
		modulation::followStructureNow(song, project::OwnerKey::of(owner), modulation::StructureKind::Cables);
	}
}

} // namespace deluge::edits::cables
