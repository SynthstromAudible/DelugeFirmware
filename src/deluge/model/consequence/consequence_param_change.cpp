/*
 * Copyright © 2017-2023 Synthstrom Audible Limited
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

#include "model/consequence/consequence_param_change.h"
#include "definitions_cxx.hpp"
#include "model/clip/instrument_clip.h"
#include "model/consequence/consequence.h"
#include "model/note/note_row.h"
#include "model/song/song.h"
#include "modulation/midi/midi_param_collection.h"
#include "modulation/params/param_collection.h"
#include "modulation/params/param_control.h"
#include "modulation/params/param_node_vector.h"
#include "modulation/patch/patch_cable_set.h"
#include "util/functions.h"
#include <cstring>
#include <new>

ConsequenceParamChange::ConsequenceParamChange(ModelStackWithAutoParam const* modelStack, bool stealData) {
	type = Consequence::PARAM_CHANGE;
	memcpy(modelStackMemory, modelStack, sizeof(ModelStackWithParamId));
	NoteRow* noteRow = modelStack->getNoteRowAllowNull();
	paramsBelongToNoteRow = (noteRow != nullptr && modelStack->paramManager == &noteRow->paramManager);

	modelStack->autoParam->captureState(state, stealData);
}

PLACE_SDRAM_TEXT bool ConsequenceParamChange::isBackedUp(Song* song, ParamCollection const* collection) {
	for (int32_t i = 0; i < song->backedUpParamManagers.getNumElements(); ++i) {
		auto* backup = static_cast<BackedUpParamManager*>(song->backedUpParamManagers.getElementAddress(i));
		for (auto* summary = backup->paramManager.summaries; summary != backup->paramManager.paramCollectionsEnd();
		     ++summary) {
			if (summary->paramCollection == collection) {
				return true;
			}
		}
	}
	return false;
}

PLACE_SDRAM_TEXT Error ConsequenceParamChange::reservePatching(TimeType /*time*/, ModelStack* modelStackWithSong,
                                                               PatchingReservation& reservation) {
	// The stack is the union's active member.
	// NOLINTNEXTLINE(cppcoreguidelines-pro-type-union-access)
	ModelStackWithParamId& stack = modelStack;
	if (paramsBelongToNoteRow && !refreshNoteRowPointers(stack)
	    && !isBackedUp(modelStackWithSong->song, stack.paramCollection)) {
		return Error::NONE; // The NoteRow is gone, and these params with it
	}
	ParamCollection* collection = stack.paramCollection;
	if (collection->getParamKind() != deluge::modulation::params::Kind::PATCH_CABLE) {
		return Error::NONE;
	}
	auto* cables = static_cast<PatchCableSet*>(collection);
	ClipParamValue* scalar = cables->getClipValueStorage(stack.paramId);
	if (scalar == nullptr) {
		// A free cable slot too, which, e.g., a preset save may have filled since.
		return reservation.addRoute(cables);
	}
	// Restoring a route to no automation, offset or baseline deletes it, freeing its slot for routes created after.
	bool deletes = state.nodes.getNumElements() == 0 && state.clipValue == 0 && scalar->getPresetValue() == 0;
	return !deletes || reservation.removeRoute(cables) ? Error::NONE : Error::INSUFFICIENT_RAM;
}

Error ConsequenceParamChange::revert(TimeType time, ModelStack* modelStackWithSong) {

	// We only actually store one state at a time - either the before, or the after. As we revert in either direction,
	// we swap our stored state with that of the param in question - like, actually swap the pointer to the
	// ParamNodeVector, so it's real efficient!

	if (paramsBelongToNoteRow && !refreshNoteRowPointers(modelStack)) {
		return Error::NONE; // The NoteRow is gone, and these params with it
	}

	modelStack.paramCollection->remotelySwapParamState(&state, &modelStack);

	return Error::NONE;
}

// NoteRows are stored by value in the Clip's NoteRowVector, which moves them when rows are added or removed, so the
// NoteRow, ParamManager and summary pointers copied when this was recorded can be stale by now. The ParamCollection
// itself is allocated separately and doesn't move, so find the NoteRow whose ParamManager holds it now.
PLACE_SDRAM_TEXT bool ConsequenceParamChange::refreshNoteRowPointers(ModelStackWithParamId& modelStack) {
	auto* clip = static_cast<InstrumentClip*>(modelStack.getTimelineCounter());
	for (int32_t i = 0; i < clip->noteRows.getNumElements(); i++) {
		NoteRow* noteRow = clip->noteRows.getElement(i);
		for (ParamCollectionSummary* summary = noteRow->paramManager.summaries;
		     summary != noteRow->paramManager.paramCollectionsEnd(); summary++) {
			if (summary->paramCollection == modelStack.paramCollection) {
				modelStack.setNoteRow(noteRow, clip->getNoteRowId(noteRow, i));
				modelStack.paramManager = &noteRow->paramManager;
				modelStack.summary = summary;
				return true;
			}
		}
	}
	return false;
}

namespace {
// The cable of the route a patch cable parameter ID names, if the clip has it.
PLACE_SDRAM_TEXT PatchCable* routeCable(ParamCollection* collection, int32_t param_id) {
	if (collection->getParamKind() != deluge::modulation::params::Kind::PATCH_CABLE) {
		return nullptr;
	}
	auto* cables = static_cast<PatchCableSet*>(collection);
	PatchSource source = PatchSource::NOT_AVAILABLE;
	ParamDescriptor destination;
	PatchCableSet::dissectParamId(param_id, &destination, &source);
	uint8_t c = cables->getPatchCableIndex(source, destination);
	return c != 255 ? &cables->patchCables[c] : nullptr;
}
} // namespace

PLACE_SDRAM_TEXT ConsequenceClipValueChange::ConsequenceClipValueChange(ModelStackWithAutoParam const* model_stack,
                                                                        bool silent_for_inactive_midi_clips)
    : clip_value_(model_stack->autoParam->getUnclampedClipValue()),
      silent_for_inactive_midi_clips_(silent_for_inactive_midi_clips) {
	type = Consequence::CLIP_VALUE_CHANGE;
	memcpy(model_stack_memory_.data(), model_stack, sizeof(ModelStackWithParamId));
	NoteRow* note_row = model_stack->getNoteRowAllowNull();
	belongs_to_note_row_ = note_row != nullptr && model_stack->paramManager == &note_row->paramManager;
	if (PatchCable* cable = routeCable(model_stack->paramCollection, model_stack->paramId); cable != nullptr) {
		polarity_ = cable->polarity;
	}
}

PLACE_SDRAM_TEXT bool ConsequenceClipValueChange::records(ParamCollection const* collection, int32_t param_id) const {
	// NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)
	auto const* stack = reinterpret_cast<ModelStackWithParamId const*>(model_stack_memory_.data());
	return stack->paramCollection == collection && stack->paramId == param_id;
}

PLACE_SDRAM_TEXT Error ConsequenceClipValueChange::revert(TimeType /*time*/, ModelStack* /*model_stack*/) {
	if (belongs_to_note_row_ && !ConsequenceParamChange::refreshNoteRowPointers(recorded())) {
		return Error::NONE; // The NoteRow is gone, and these params with it
	}
	// Recreating a route sets up patching, which writes onto the stack it's given, up to a full-sized one. Work on a
	// copy, so the recorded parameter stays the one the next undo or redo acts on.
	alignas(ModelStackWithAutoParam) std::array<char, MODEL_STACK_MAX_SIZE> memory{};
	memcpy(memory.data(), model_stack_memory_.data(), sizeof(ModelStackWithParamId));
	// NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)
	auto* stack = reinterpret_cast<ModelStackWithParamId*>(memory.data());
	ParamCollection* collection = stack->paramCollection;
	// A route the change deleted comes back with the polarity it had, and one the revert deletes keeps its polarity
	// here for the next.
	PatchCable* cable = routeCable(collection, stack->paramId);
	bool recreated = cable == nullptr;
	Polarity polarity = cable != nullptr ? cable->polarity : polarity_;
	ModelStackWithAutoParam* param_stack = collection->getAutoParamFromId(stack, true);
	AutoParam* param = param_stack->autoParam;
	if (param == nullptr) {
		return Error::INSUFFICIENT_RAM;
	}
	ClipParamValue* clip = collection->getClipValueStorage(param_stack->paramId);
	if (clip == nullptr) {
		return Error::NONE;
	}
	if (recreated) {
		cable = routeCable(collection, stack->paramId);
	}
	if (recreated && cable != nullptr && PatchCable::hasPolarity(cable->from)) {
		// Setting the polarity updates what rendering reads, so no patching setup is needed.
		cable->polarity = polarity_;
	}
	polarity_ = polarity;
	int64_t current = clip->getUnclampedValue();
	int32_t old_value = param->getCurrentValue();
	bool automated = param->isAutomated();
	// Absolute automation, e.g. the song's tempo, kept its values when the clip value changed, so keeps them again.
	if (automated && deluge::modulation::params::hasAbsoluteAutomation(collection->getParamKind(), stack->paramId)) {
		param->setUnclampedClipValueKeepingCurve(clip_value_);
	}
	else {
		clip->setUnclampedValue(clip_value_);
	}
	clip_value_ = current;
	MIDIParamCollection::InactiveClipsSilent silent(silent_for_inactive_midi_clips_);
	collection->notifyParamModifiedInSomeWay(param_stack, old_value, false, automated, automated);
	return Error::NONE;
}

// Recreating a route needs a free cable slot and patching. Restoring one to no automation, offset or baseline deletes
// it, freeing its slot for routes created after.
PLACE_SDRAM_TEXT Error ConsequenceClipValueChange::reservePatching(TimeType /*time*/, ModelStack* model_stack,
                                                                   PatchingReservation& reservation) {
	ModelStackWithParamId& stack = recorded();
	if (belongs_to_note_row_ && !ConsequenceParamChange::refreshNoteRowPointers(stack)
	    && !ConsequenceParamChange::isBackedUp(model_stack->song, stack.paramCollection)) {
		return Error::NONE; // The NoteRow is gone, and these params with it
	}
	ParamCollection* collection = stack.paramCollection;
	if (collection->getParamKind() != deluge::modulation::params::Kind::PATCH_CABLE) {
		return Error::NONE;
	}
	auto* cables = static_cast<PatchCableSet*>(collection);
	ClipParamValue* clip = cables->getClipValueStorage(stack.paramId);
	if (clip == nullptr) {
		return reservation.addRoute(cables);
	}
	AutoParam* param = cables->getParam(stack.paramId);
	bool deletes = (param == nullptr || !param->isAutomated()) && clip_value_ == 0 && clip->getPresetValue() == 0;
	return !deletes || reservation.removeRoute(cables) ? Error::NONE : Error::INSUFFICIENT_RAM;
}
