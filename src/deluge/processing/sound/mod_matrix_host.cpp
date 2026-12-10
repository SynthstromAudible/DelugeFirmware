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
#include "processing/sound/mod_matrix_host.h"

#include "modulation/params/param_manager.h"
#include "modulation/patch/patch_cable.h"
#include "modulation/patch/patch_cable_set.h"
#include "processing/players/playing_value.h"
#include "processing/sound/sound.h"

ModMatrixHost::ModMatrixHost(Sound& sound, ParamManager& paramManager)
    : sound_(sound), paramManager_(paramManager), cables_(*paramManager.getPatchCableSet()) {
}

std::optional<size_t> ModMatrixHost::find(const deluge::synth::CableRecord& cable) const {
	return cables_.records().find(cable.source, cable.target);
}

deluge::instruments::classic::CableRecords ModMatrixHost::listed() const {
	deluge::instruments::classic::CableRecords records;
	for (const deluge::project::DocCable& cable : cables_.cableList()) {
		deluge::synth::CableTarget target;
		PatchSource source;
		PatchCableSet::dissectParamId(cable.depth.value, &target, &source);
		(void)records.append({source, target, static_cast<deluge::synth::CablePolarity>(cable.polarity)});
	}
	return records;
}

std::optional<size_t> ModMatrixHost::toList(size_t compiled) const {
	if (compiled >= cables_.records().size()) {
		return std::nullopt;
	}
	const deluge::synth::CableRecord& cable = cables_.records()[compiled];
	return listed().find(cable.source, cable.target);
}

CableEdit ModMatrixHost::finish(deluge::instruments::classic::CableDelta delta, deluge::project::DocAutoParam lane) {
	// The records an undo or redo puts back are the list's, in edit order; the index is the cable's place there.
	delta.records_after = listed();
	const deluge::synth::CableRecord& edited =
	    delta.op == deluge::instruments::classic::CableDelta::Op::Remove ? delta.before : delta.after;
	if (const std::optional<size_t> i = delta.records_after.find(edited.source, edited.target)) {
		delta.index = static_cast<uint8_t>(*i);
	}
	return {std::move(delta), std::move(lane)};
}

std::optional<CableEdit> ModMatrixHost::addCable(deluge::synth::CableRecord cable) {
	std::optional<deluge::instruments::classic::CableDelta> delta =
	    deluge::instruments::classic::begin_add(listed(), cable);
	if (!delta || cables_.appendCable(cable) == nullptr) {
		return std::nullopt;
	}
	cables_.setupPatching(sound_, paramManager_);
	return finish(std::move(*delta));
}

std::optional<CableEdit> ModMatrixHost::removeCable(size_t index) {
	const std::optional<size_t> at = toList(index);
	if (!at) {
		return std::nullopt;
	}
	std::optional<deluge::instruments::classic::CableDelta> delta =
	    deluge::instruments::classic::begin_remove(listed(), *at);
	if (!delta) {
		return std::nullopt;
	}
	deluge::project::DocAutoParam lane = *cables_.docForParam(static_cast<int32_t>(index));
	cables_.deletePatchCable(sound_, paramManager_, static_cast<uint8_t>(index));
	return finish(std::move(*delta), std::move(lane));
}

std::optional<CableEdit> ModMatrixHost::setPolarity(size_t index, deluge::synth::CablePolarity polarity) {
	const std::optional<size_t> at = toList(index);
	if (!at) {
		return std::nullopt;
	}
	std::optional<deluge::instruments::classic::CableDelta> delta =
	    deluge::instruments::classic::begin_set_polarity(listed(), *at, polarity);
	if (!delta) {
		return std::nullopt;
	}
	cables_.setPolarity(static_cast<uint8_t>(index), static_cast<Polarity>(polarity));
	cables_.setupPatching(sound_, paramManager_);
	return finish(std::move(*delta));
}

std::optional<CableEdit> ModMatrixHost::reroute(size_t index, deluge::synth::CableTarget target) {
	const std::optional<size_t> at = toList(index);
	if (!at) {
		return std::nullopt;
	}
	std::optional<deluge::instruments::classic::CableDelta> delta =
	    deluge::instruments::classic::begin_reroute(listed(), *at, target);
	if (!delta) {
		return std::nullopt;
	}
	cables_.retarget(static_cast<uint8_t>(index), target);
	cables_.setupPatching(sound_, paramManager_);
	return finish(std::move(*delta));
}

void ModMatrixHost::apply(CableEdit& edit, TimeType time) {
	using Op = deluge::instruments::classic::CableDelta::Op;
	using deluge::instruments::classic::CableSide;
	const deluge::instruments::classic::CableDelta& delta = edit.delta;
	const CableSide side = time == AFTER ? CableSide::After : CableSide::Before;
	// A rerouted cable changes identity across the edit, so its depth is carried from one identity to the other; an
	// added or removed one takes its depth with it while it is out of the clip.
	const deluge::synth::CableRecord& leaving = side == CableSide::After ? delta.before : delta.after;
	const deluge::synth::CableRecord& arriving = side == CableSide::After ? delta.after : delta.before;
	if (delta.op == Op::Reroute || !delta.present_at(side)) {
		if (const std::optional<size_t> i = find(delta.op == Op::Reroute ? leaving : delta.cable())) {
			edit.lane = *cables_.docForParam(static_cast<int32_t>(*i));
		}
	}
	const bool restores = delta.op == Op::Reroute || (delta.present_at(side) && delta.op != Op::SetPolarity);
	const CableDepth restored{delta.op == Op::Reroute ? arriving : delta.cable(), edit.lane};
	cables_.replaceRecords(sound_, paramManager_, side == CableSide::After ? delta.records_after : delta.records_before,
	                       restores ? &restored : nullptr);
	// The param the cable goes to recomputes with its depth back (or gone).
	sound_.recalculatePatchingToParam(delta.cable().target.param_index(), &paramManager_);
	if (delta.op == Op::Reroute) {
		sound_.recalculatePatchingToParam(delta.after.target.param_index(), &paramManager_);
	}
}

std::optional<CableEdit> ModMatrixHost::ensureCable(PatchSource source, deluge::synth::CableTarget target) {
	if (!deluge::instruments::classic::needs_cable(listed(), source, target)) {
		return std::nullopt;
	}
	return addCable(
	    {source, target, static_cast<deluge::synth::CablePolarity>(PatchCable::getDefaultPolarity(source))});
}

std::optional<CableEdit> ModMatrixHost::settleDepth(size_t index, bool clipActive) {
	if (index >= cables_.records().size()) {
		return std::nullopt;
	}
	const bool holdsSomething = deluge::players::containsSomething(
	    cables_, PatchCableSet::getParamId(cables_.patchCables[index].destination, cables_.patchCables[index].from), 0);
	if (!deluge::instruments::classic::settles(holdsSomething, clipActive)) {
		return std::nullopt;
	}
	return removeCable(index);
}
