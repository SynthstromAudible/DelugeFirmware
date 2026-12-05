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

#include "model/project_bridge/param_build.h"

#include "arp/params.h"
#include "model/drum/drum.h"
#include "model/fx/chain_params.h"
#include "model/output.h"
#include "model/project_bridge/param_ids.h"
#include "modulation/midi/midi_param_collection.h"
#include "modulation/params/param_manager.h"
#include "modulation/params/param_set.h"
#include "modulation/patch/patch_cable_set.h"
#include "processing/sound/sound.h"
#include "project/song.h"

namespace deluge::bridge {

namespace params = deluge::modulation::params;

namespace {

/// The collections an owner kind's manager holds.
enum class Shape : uint8_t { SOUND, KIT, MIDI, CV, AUDIO, DRUM_ARP };

Shape shape_of(const ParamOwner& owner) {
	if (const auto* drum = std::get_if<Drum*>(&owner)) {
		return (*drum)->type == DrumType::SOUND ? Shape::SOUND : Shape::DRUM_ARP;
	}
	switch (std::get<Output*>(owner)->type) {
	case OutputType::SYNTH:
		return Shape::SOUND;
	case OutputType::KIT:
		return Shape::KIT;
	case OutputType::MIDI_OUT:
		return Shape::MIDI;
	case OutputType::CV:
		return Shape::CV;
	default:
		return Shape::AUDIO;
	}
}

/// Set @p into up for @p shape, at the kind's defaults.
Error setup(Shape shape, ParamManagerForTimeline& into) {
	switch (shape) {
	case Shape::SOUND:
		if (const Error error = into.setupWithPatching(); error != Error::NONE) {
			return error;
		}
		Sound::initParams(&into);
		return Error::NONE;
	case Shape::KIT:
		if (const Error error = into.setupUnpatched(arp::Owner::KIT); error != Error::NONE) {
			return error;
		}
		model::initGlobalParams(&into);
		return Error::NONE;
	case Shape::MIDI:
		return into.setupMIDI();
	case Shape::CV:
		return into.setupArpOnly(arp::Owner::CLIP);
	case Shape::DRUM_ARP:
		return into.setupArpOnly(arp::Owner::ROW);
	case Shape::AUDIO:
		if (const Error error = into.setupUnpatched(); error != Error::NONE) {
			return error;
		}
		model::initGlobalParams(&into);
		return Error::NONE;
	}
	return Error::NONE;
}

/// Make @p cables the cables @p slot names, its depths and records the slot's. False when out of memory.
bool build_cables(project::DocParamManager& slot, PatchCableSet& cables) {
	for (const project::DocCable& cable : slot.cables) {
		synth::CableTarget target;
		PatchSource source;
		PatchCableSet::dissectParamId(cable.depth.value, &target, &source);
		if (cables.appendCable({source, target, static_cast<synth::CablePolarity>(cable.polarity)}) == nullptr) {
			return false;
		}
	}
	cables.bindDepthsExternal(slot.cable_depths);
	cables.relocateRecordsInto(slot.cables);
	for (int32_t c = 0; c < cables.numPatchCables; c++) {
		cables.patchCables[c].param.playBase(*cables.docForParam(c)); // its flags are set by the patching's compile
	}
	return true;
}

/// Make @p midi's CCs the ones @p slot names, reading their lanes there. False when out of memory.
bool build_ccs(project::DocParamManager& slot, MIDIParamCollection& midi) {
	for (const project::DocMidiParam& cc : slot.midi_params) {
		if (midi.params.getOrCreateParamFromCC(cc.cc, cc.param.current_value) == nullptr) {
			return false;
		}
	}
	midi.bindDomMidiExternal(&slot.midi_params);
	for (int32_t i = 0; i < std::ssize(midi.params); i++) {
		midi.params[i].param.playBase(*midi.docForParam(i)); // the collection keeps no per-CC flags
	}
	return true;
}

/// Bind @p set to its store in @p slot as it stands there, or, when the slot holds none, make the set's defaults the
/// slot's store.
void bind_set(project::DocParamManager& slot, ParamSet& set, ParamCollectionSummary& summary) {
	std::optional<project::DocParamSet>* store = storeFor(slot, set.getParamKind());
	if (store == nullptr) {
		return;
	}
	if (store->has_value()) {
		set.bindDomStoreExternal(&**store);
		set.projectFromStoreAfterRead(&summary);
		return;
	}
	set.bindDomStore();
	*store = *set.domStore();
	set.bindDomStoreExternal(&**store);
}

} // namespace

bool build_from_model(project::Song& project, const ParamOwner& owner, const ParamOwnerKey& key,
                      ParamManagerForTimeline& into) {
	if (setup(shape_of(owner), into) != Error::NONE) {
		into.destructAndForgetParamCollections();
		return false;
	}
	project::DocParamManager& slot = tree_slot(project, key);
	if (slot.expression.has_value()
	    && into.getOrCreateExpressionParamSet(std::holds_alternative<Drum*>(owner)) == nullptr) {
		into.destructAndForgetParamCollections();
		return false;
	}
	for (ParamCollectionSummary& summary : into.summaries) {
		ParamCollection* collection = summary.paramCollection;
		if (collection == nullptr) {
			break;
		}
		bool built = true;
		switch (collection->getParamKind()) {
		case params::Kind::PATCH_CABLE:
			built = build_cables(slot, *static_cast<PatchCableSet*>(collection));
			break;
		case params::Kind::MIDI:
			built = build_ccs(slot, *static_cast<MIDIParamCollection*>(collection));
			break;
		default:
			bind_set(slot, *static_cast<ParamSet*>(collection), summary);
			break;
		}
		if (!built) {
			into.destructAndForgetParamCollections();
			return false;
		}
	}
	return true;
}

void copy_lanes(project::Song& project, const ParamOwnerKey& from, const ParamOwnerKey& to) {
	const project::DocParamManager* source = find_tree_slot(project, from);
	if (source == nullptr) {
		return;
	}
	project::DocParamManager copy = *source; // allocated before the slot is touched
	project::EditGuard guard{project::ModelEdit::PARAM_STORE};
	tree_slot(project, to) = std::move(copy);
}

} // namespace deluge::bridge
