/*
 * Copyright © 2026 Sean Ditny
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

#include "gui/views/view.h"
#include "model/action/action.h"
#include "model/action/action_logger.h"
#include "model/consequence/consequence_param_change.h"
#include "model/instrument/kit.h"
#include "model/output_parameter_visitors.h"
#include "modulation/automation/auto_param.h"
#include "modulation/midi/midi_param.h"
#include "modulation/midi/midi_param_collection.h"
#include "modulation/patch/patch_cable_set.h"
#include "processing/sound/sound.h"
#include "storage/preset_save_values.h"
#include <algorithm>
#include <array>
#include <span>
#include <utility>

using deluge::modulation::params::Kind;

namespace {
// Create the parameter in every clip and backed-up manager which lacks it, at the baseline with no offset,
// so it follows the baseline. This changes no value. A route created takes the polarity saved, as written to the file.
PLACE_SDRAM_TEXT Error materializePresetParameter(Output* output, Song* song, ModControllable* owner, Kind kind,
                                                  int32_t id, int32_t baseline,
                                                  std::optional<Polarity> polarity = std::nullopt) {
	PatchSource source = PatchSource::NOT_AVAILABLE;
	ParamDescriptor destination;
	PatchCableSet::dissectParamId(id, &destination, &source);
	if (kind == Kind::PATCH_CABLE) {
		// Creating a route fails only at the cable limit. Check every manager first, so a failure creates none.
		Error error = visitOutputParameters(
		    output, song, owner, kind, id,
		    [&](ModelStackWithParamId* stack, Clip*) {
			    auto* cables = static_cast<PatchCableSet*>(stack->paramCollection);
			    bool full = cables->getClipValueStorage(id) == nullptr && cables->numPatchCables >= kMaxNumPatchCables;
			    return full ? Error::INSUFFICIENT_RAM : Error::NONE;
		    },
		    true);
		if (error != Error::NONE) {
			return error;
		}
	}
	else if (kind == Kind::MIDI) {
		// Creating a CC needs room in each clip's CC array. Make it in every manager first, so a failure creates none.
		Error error = visitOutputParameters(
		    output, song, owner, kind, id,
		    [&](ModelStackWithParamId* stack, Clip*) {
			    auto* ccs = static_cast<MIDIParamCollection*>(stack->paramCollection);
			    bool room = ccs->getClipValueStorage(id) != nullptr || ccs->params.reserve(1);
			    return room ? Error::NONE : Error::INSUFFICIENT_RAM;
		    },
		    true);
		if (error != Error::NONE) {
			return error;
		}
	}
	return visitOutputParameters(
	    output, song, owner, kind, id,
	    [&](ModelStackWithParamId* stack, Clip*) {
		    owner->bindPresetValues(stack->paramManager);
		    bool existed = stack->paramCollection->getClipValueStorage(id) != nullptr;
		    auto* param = stack->paramCollection->getAutoParamFromId(stack, true)->autoParam;
		    if (param == nullptr) {
			    return Error::INSUFFICIENT_RAM;
		    }
		    if (!existed) {
			    stack->paramCollection->getClipValueStorage(id)->setValue(baseline);
			    if (polarity.has_value()) {
				    auto* cables = static_cast<PatchCableSet*>(stack->paramCollection);
				    uint8_t c = cables->getPatchCableIndex(source, destination);
				    // Setting the polarity updates what rendering reads, so no patching setup is needed.
				    cables->patchCables[c].polarity = *polarity;
			    }
		    }
		    return Error::NONE;
	    },
	    true);
}

// Undo records hold a clip's absolute value. Shift those of a clip which keeps its offset through a
// baseline change, so undoing its earlier edit restores that offset against the new baseline.
PLACE_SDRAM_TEXT void shiftClipHistory(const ParamCollection* collection, int32_t id, int64_t difference) {
	for (Action* list : actionLogger.firstAction) {
		for (Action* action = list; action != nullptr; action = action->nextAction) {
			for (auto* cons = action->firstConsequence; cons != nullptr; cons = cons->next) {
				if (cons->type == Consequence::CLIP_VALUE_CHANGE) {
					auto* change = static_cast<ConsequenceClipValueChange*>(cons);
					if (change->records(collection, id)) {
						change->shift(difference);
					}
					continue;
				}
				if (cons->type != Consequence::PARAM_CHANGE) {
					continue;
				}
				auto* change = static_cast<ConsequenceParamChange*>(cons);
				// Only compare the recorded collection; never dereference it.
				// NOLINTNEXTLINE(cppcoreguidelines-pro-type-union-access)
				const auto& recorded = change->modelStack;
				if (recorded.paramCollection != collection || recorded.paramId != id) {
					continue;
				}
				auto& state = change->state;
				int32_t old_base = ClipParamValue::resolve(state.clipValue);
				state.clipValue += difference;
				state.nodeBase = ClipParamValue::resolve(int64_t{state.nodeBase}
				                                         + ClipParamValue::resolve(state.clipValue) - old_base);
				state.value = ClipParamValue::resolve(int64_t{state.value} + difference);
			}
		}
	}
}
// A preset saved at a parameter's unchanged baseline still gives the clips and backups lacking the parameter one,
// following the baseline. A route created without its baseline moving isn't announced, so active clips recalculate
// their patching to it.
PLACE_SDRAM_TEXT Error materializeUnchangedParameter(Output* output, Song* song, ModControllable* owner, Kind kind,
                                                     int32_t id, int32_t baseline,
                                                     std::optional<Polarity> polarity = std::nullopt) {
	Error missing = visitOutputParameters(
	    output, song, owner, kind, id,
	    [&](ModelStackWithParamId* stack, Clip*) {
		    return stack->paramCollection->getClipValueStorage(id) == nullptr ? Error::RESULT_TAG_UNUSED : Error::NONE;
	    },
	    true);
	if (missing == Error::NONE) {
		return Error::NONE;
	}
	Error error = materializePresetParameter(output, song, owner, kind, id, baseline, polarity);
	if (error == Error::NONE && kind == Kind::PATCH_CABLE) {
		output->recalculateActivePatching(song, owner, id);
	}
	return error;
}
} // namespace

PLACE_SDRAM_TEXT Error Output::preparePresetParameter(Song* song, ModControllable* owner, Kind kind, int32_t id,
                                                      int32_t value) {
	if (kind == Kind::PATCH_CABLE) {
		// Routes need no memory beyond each manager's fixed cable slots, which the save's check counted. The rebase
		// creates them, once the routes the save clears have freed their slots, and finds each a baseline slot.
		return Error::NONE;
	}
	auto* preset = owner->getPresetValueStorage(kind, id);
	if (preset == nullptr) {
		return Error::INSUFFICIENT_RAM;
	}
	if (*preset == value) {
		// Clips lacking a MIDI CC still gain it, so allocate it now, before any baseline changes.
		return kind == Kind::MIDI ? materializeUnchangedParameter(this, song, owner, kind, id, value) : Error::NONE;
	}
	return materializePresetParameter(this, song, owner, kind, id, *preset);
}

PLACE_SDRAM_TEXT void Output::recalculateActivePatching(Song* song, ModControllable* owner, int32_t id) {
	PatchSource source = PatchSource::NOT_AVAILABLE;
	ParamDescriptor destination;
	PatchCableSet::dissectParamId(id, &destination, &source);
	static_cast<void>(
	    visitOutputParameters(this, song, owner, Kind::PATCH_CABLE, id, [&](ModelStackWithParamId* stack, Clip* clip) {
		    if (clip->isActiveOnOutput()) {
			    static_cast<Sound*>(stack->modControllable)
			        ->recalculatePatchingToParam(destination.getJustTheParam(),
			                                     static_cast<ParamManagerForTimeline*>(stack->paramManager));
		    }
		    return Error::NONE;
	    }));
}

PLACE_SDRAM_TEXT void Output::deleteEmptyBackedUpRoutes(Song* song, ModControllable* owner, int32_t id) {
	PatchSource source = PatchSource::NOT_AVAILABLE;
	ParamDescriptor destination;
	PatchCableSet::dissectParamId(id, &destination, &source);
	static_cast<void>(
	    visitBackedUpParameters(song, owner, Kind::PATCH_CABLE, id, [&](ModelStackWithParamId* stack, Clip*) {
		    auto* cables = static_cast<PatchCableSet*>(stack->paramCollection);
		    auto* scalar = cables->getClipValueStorage(id);
		    uint8_t c = cables->getPatchCableIndex(source, destination);
		    if (scalar == nullptr || c == 255 || scalar->getPresetValue() != 0 || scalar->getOffset() != 0
		        || cables->patchCables[c].param.isAutomated()) {
			    return Error::NONE;
		    }
		    // Patching writes further fields onto the stack it's given, so give it a full-sized copy.
		    std::array<char, MODEL_STACK_MAX_SIZE> memory{};
		    copyModelStack(memory.data(), stack, sizeof(ModelStackWithParamCollection));
		    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)
		    cables->deletePatchCable(reinterpret_cast<ModelStackWithParamCollection*>(memory.data()), c);
		    return Error::NONE;
	    }));
}

PLACE_SDRAM_TEXT void Output::shiftPresetOffsets(Song* song, Kind kind, int32_t id, const int32_t* preset,
                                                 int64_t shift) {
	auto shift_manager = [&](ParamManager& manager) {
		for (auto* summary = manager.summaries; summary != manager.paramCollectionsEnd(); ++summary) {
			auto* collection = summary->paramCollection;
			if (collection->getParamKind() == kind) {
				auto* scalar = collection->getClipValueStorage(id);
				if (scalar != nullptr) {
					scalar->shiftOffset(preset, shift);
				}
			}
		}
	};
	for (Clip* candidate : AllClips::everywhere(song)) {
		shift_manager(candidate->paramManager);
		if (candidate->type == ClipType::INSTRUMENT) {
			auto* instrument_clip = static_cast<InstrumentClip*>(candidate);
			shift_manager(instrument_clip->backedUpParamManagerMIDI);
			auto& rows = instrument_clip->noteRows;
			for (int32_t r = 0; r < rows.getNumElements(); ++r) {
				shift_manager(rows.getElement(r)->paramManager);
			}
		}
	}
	for (int32_t i = 0; i < song->backedUpParamManagers.getNumElements(); ++i) {
		auto* backup = static_cast<BackedUpParamManager*>(song->backedUpParamManagers.getElementAddress(i));
		shift_manager(backup->paramManager);
	}
}

PLACE_SDRAM_TEXT Error Output::announcePresetParameterChange(Song* song, ModControllable* owner, Kind kind, int32_t id,
                                                             int32_t previous, const ParamManager* preserved,
                                                             int64_t offset_shift) {
	return visitOutputParameters(this, song, owner, kind, id, [&](ModelStackWithParamId* stack, Clip* clip) -> Error {
		auto* collection = stack->paramCollection;
		auto* scalar = collection->getClipValueStorage(id);
		auto* param_stack = collection->getAutoParamFromId(stack, false);
		if (!scalar || !param_stack->autoParam) {
			return Error::NONE;
		}
		auto* param = param_stack->autoParam;
		int32_t old_scalar = stack->paramManager == preserved
		                         ? scalar->getValue()
		                         : ClipParamValue::resolve(int64_t{previous} + scalar->getOffset() - offset_shift);
		int32_t old_value = ClipParamValue::resolve(int64_t{old_scalar} + param->getAutomationOffset());
		bool automated = param->isAutomated();
		// The displayed baseline changed even if an effective value was clamped,
		// or this is an inactive MIDI clip whose CC must not be transmitted.
		view.notifyParamAutomationOccurred(stack->paramManager);
		// Inactive MIDI clips must not transmit their different local values.
		if (kind != Kind::MIDI || clip->isActiveOnOutput()) {
			collection->notifyParamModifiedInSomeWay(param_stack, old_value, false, automated, automated);
		}
		return Error::NONE;
	});
}

PLACE_SDRAM_TEXT Error Output::rebasePresetParameter(Song* song, ModControllable* owner, Kind kind, int32_t id,
                                                     int32_t value, ParamManager* saved,
                                                     std::optional<Polarity> polarity) {
	int32_t* preset = nullptr;
	if (kind == Kind::PATCH_CABLE) {
		auto* audio = static_cast<ModControllableAudio*>(owner);
		// Without a slot, a route already has the zero baseline.
		if (*audio->getPresetPatchCableValues().find(id) == value) {
			return value != 0 ? materializeUnchangedParameter(this, song, owner, kind, id, value, polarity)
			                  : Error::NONE;
		}
		preset = owner->getPresetValueStorage(kind, id);
		if (preset == nullptr) {
			preset = audio->reuseZeroPresetPatchCable(song, id);
		}
	}
	else {
		preset = owner->getPresetValueStorage(kind, id);
	}
	if (preset == nullptr) {
		return Error::INSUFFICIENT_RAM;
	}
	int32_t previous = *preset;
	if (previous == value) {
		return kind == Kind::MIDI ? materializeUnchangedParameter(this, song, owner, kind, id, value) : Error::NONE;
	}
	if (kind != Kind::PATCH_CABLE || value != 0) {
		Error error = materializePresetParameter(this, song, owner, kind, id, previous, polarity);
		if (error != Error::NONE) {
			return error;
		}
	}
	// The saved manager keeps the values it saved. Every other clip, note row and backup keeps its
	// offset and relative curve, so moves with the baseline.
	for (auto* summary = saved->summaries; summary != saved->paramCollectionsEnd(); ++summary) {
		auto* collection = summary->paramCollection;
		auto* scalar = collection->getParamKind() == kind ? collection->getClipValueStorage(id) : nullptr;
		if (scalar != nullptr) {
			scalar->preserveBeforePresetChange(preset, value);
		}
	}
	rebasePresetHistory(owner, kind, id, int64_t{value} - previous);
	// Each other clip keeps its offset, so its undo records move with the baseline.
	Error shifted = visitOutputParameters(
	    this, song, owner, kind, id,
	    [&](ModelStackWithParamId* stack, Clip*) {
		    if (stack->paramManager != saved) {
			    shiftClipHistory(stack->paramCollection, id, int64_t{value} - previous);
		    }
		    return Error::NONE;
	    },
	    true);
	if (shifted != Error::NONE) {
		return shifted;
	}
	*preset = value;
	parameterBaselinesChanged();
	Error error = announcePresetParameterChange(song, owner, kind, id, previous, saved);
	if (kind == Kind::PATCH_CABLE && value == 0) {
		deleteEmptyBackedUpRoutes(song, owner, id);
	}
	return error;
}

namespace {
// Whether the preset gives a route a zero baseline: it saved it at zero, or didn't save it.
bool savedAtZero(PresetSaveValues& saved, const ParamCollection* cables, int32_t id) {
	auto value = saved.find(cables, id);
	return !value.has_value() || *value == 0;
}

// Routes in the baseline table which the preset did not save, or saved at zero, get a zero baseline. Cleared before
// saved routes are rebased, so each saved route finds a slot: the table can then hold every route of one clip.
PLACE_SDRAM_TEXT Error clearUnsavedPatchCables(Output* output, Song* song, ModControllable* owner,
                                               ParamManager* manager, PresetSaveValues& saved) {
	const ParamCollection* cables = nullptr;
	for (auto* summary = manager->summaries; summary != manager->paramCollectionsEnd(); ++summary) {
		if (summary->paramCollection->getParamKind() == Kind::PATCH_CABLE) {
			cables = summary->paramCollection;
		}
	}
	if (cables == nullptr) {
		return Error::NONE;
	}
	const auto& table = static_cast<ModControllableAudio*>(owner)->getPresetPatchCableValues();
	// Clearing a route only zeroes its entry, so the table doesn't change shape.
	for (const auto& entry : std::span(table.entries).first(table.count)) {
		auto id = static_cast<int32_t>(entry.id);
		if (entry.value != 0 && savedAtZero(saved, cables, id)) {
			Error error = output->rebasePresetParameter(song, owner, Kind::PATCH_CABLE, id, 0, manager);
			if (error != Error::NONE) {
				return error;
			}
		}
	}
	return Error::NONE;
}

// Applying a save creates each route it changes in every other manager lacking it, after deleting those it clears.
// Check each manager has room for all of them, and reserve memory to rebuild the patching of each manager gaining or
// losing a route, before changing anything, so a failure leaves no change behind.
PLACE_SDRAM_TEXT Error checkRouteCapacity(Output* output, Song* song, ModControllable* owner,
                                          const ParamCollection* cables, std::span<const int32_t> ids,
                                          PresetSaveValues& saved, PatchingReservation& reservation) {
	const auto& table = static_cast<ModControllableAudio*>(owner)->getPresetPatchCableValues();
	std::array<int32_t, kMaxNumPatchCables> created{};
	size_t num_created = 0;
	for (int32_t id : ids) {
		auto value = saved.find(cables, id);
		// Clips lacking a route the save gives a nonzero baseline gain it, even if its baseline doesn't change.
		if (value.has_value() && *value != 0) {
			created.at(num_created++) = id;
		}
	}
	// The routes clearUnsavedPatchCables() clears first. Each manager other than the saved one deletes those it has
	// with no offset or automation, which frees their slots for the created routes.
	std::array<int32_t, kMaxNumPatchCables> cleared{};
	size_t num_cleared = 0;
	for (const auto& entry : std::span(table.entries).first(table.count)) {
		auto id = static_cast<int32_t>(entry.id);
		if (entry.value != 0 && savedAtZero(saved, cables, id)) {
			cleared.at(num_cleared++) = id;
		}
	}
	if (num_created == 0 && num_cleared == 0) {
		return Error::NONE;
	}
	auto routes = std::span(created).first(num_created);
	auto freed_routes = std::span(cleared).first(num_cleared);
	return visitOutputParameters(
	    output, song, owner, Kind::PATCH_CABLE, num_created != 0 ? routes.front() : freed_routes.front(),
	    [&](ModelStackWithParamId* stack, Clip*) {
		    auto* set = static_cast<PatchCableSet*>(stack->paramCollection);
		    int32_t missing = 0;
		    for (int32_t id : routes) {
			    missing += static_cast<int32_t>(set->getClipValueStorage(id) == nullptr);
		    }
		    int32_t freed = 0;
		    if (set != cables) {
			    for (int32_t id : freed_routes) {
				    auto* scalar = set->getClipValueStorage(id);
				    AutoParam* param = scalar != nullptr ? set->getParam(id) : nullptr;
				    freed +=
				        static_cast<int32_t>(param != nullptr && scalar->getOffset() == 0 && !param->isAutomated());
			    }
		    }
		    if (set->numPatchCables + missing - freed > kMaxNumPatchCables) {
			    return Error::TOO_MANY_PATCH_CABLES;
		    }
		    bool clears = std::ranges::any_of(freed_routes, [&](int32_t id) { return set->getParam(id) != nullptr; });
		    bool reserved = (missing == 0 && !clears) || reservation.add(set);
		    return reserved ? Error::NONE : Error::INSUFFICIENT_RAM;
	    },
	    true);
}

// A preset save checks every manager has room for the routes it creates, then prepares storage, then rebases
// baselines, so a failure leaves no route behind and every baseline unchanged.
enum class SavePass { CHECK, PREPARE, APPLY };

// Makes room for every saved CC in each clip and backup lacking it, before any is created, so a failure creates none.
PLACE_SDRAM_TEXT Error reserveSavedCcs(Output* output, Song* song, ModControllable* owner,
                                       std::span<const int32_t> ids) {
	if (ids.empty()) {
		return Error::NONE;
	}
	return visitOutputParameters(
	    output, song, owner, Kind::MIDI, ids.front(),
	    [&](ModelStackWithParamId* stack, Clip*) {
		    auto* ccs = static_cast<MIDIParamCollection*>(stack->paramCollection);
		    int32_t missing = 0;
		    for (int32_t id : ids) {
			    missing += static_cast<int32_t>(ccs->getClipValueStorage(id) == nullptr);
		    }
		    return missing == 0 || ccs->params.reserve(missing) ? Error::NONE : Error::INSUFFICIENT_RAM;
	    },
	    true);
}

PLACE_SDRAM_TEXT Error captureSavedManager(Output* output, Song* song, ModControllable* owner, ParamManager* manager,
                                           PresetSaveValues& saved, SavePass pass, PatchingReservation& reservation) {
	owner->bindPresetValues(manager);
	if (pass == SavePass::APPLY) {
		Error error = clearUnsavedPatchCables(output, song, owner, manager, saved);
		if (error != Error::NONE) {
			return error;
		}
	}
	for (auto* summary = manager->summaries; summary != manager->paramCollectionsEnd(); ++summary) {
		auto* collection = summary->paramCollection;
		Kind kind = collection->getParamKind();
		if (kind == Kind::EXPRESSION) {
			continue;
		}
		int32_t count = 0;
		// Visit the routes and CCs the file saved, by ID: rebasing a route can delete it, moving the others, one may
		// have been deleted while the file was written, and a CC the clip lacks is saved at its baseline.
		std::array<int32_t, std::max<size_t>(kMaxNumPatchCables, kNumCCNumbersIncludingFake)> saved_ids{};
		if (kind == Kind::PATCH_CABLE || kind == Kind::MIDI) {
			saved.forEachId(collection, [&](int32_t id, int32_t) {
				if (std::cmp_less(count, saved_ids.size())) {
					saved_ids.at(count++) = id;
				}
			});
		}
		if (kind == Kind::PATCH_CABLE) {
			if (pass == SavePass::CHECK) {
				Error error = checkRouteCapacity(output, song, owner, collection,
				                                 std::span<const int32_t>(saved_ids).first(count), saved, reservation);
				if (error != Error::NONE) {
					return error;
				}
			}
		}
		else if (kind == Kind::MIDI) {
			if (pass == SavePass::CHECK) {
				Error error = reserveSavedCcs(output, song, owner, std::span<const int32_t>(saved_ids).first(count));
				if (error != Error::NONE) {
					return error;
				}
			}
		}
		else {
			count = static_cast<ParamSet*>(collection)->getNumParams();
		}
		if (pass == SavePass::CHECK) {
			continue;
		}
		for (int32_t i = 0; i < count; ++i) {
			int32_t id = i;
			if (kind == Kind::PATCH_CABLE || kind == Kind::MIDI) {
				id = saved_ids.at(i);
			}
			auto value = saved.find(collection, id);
			if (!value.has_value()) {
				continue;
			}
			std::optional<Polarity> polarity = saved.findPolarity(collection, id);
			Error error = pass == SavePass::APPLY
			                  ? output->rebasePresetParameter(song, owner, kind, id, *value, manager, polarity)
			                  : output->preparePresetParameter(song, owner, kind, id, *value);
			if (error != Error::NONE) {
				return error;
			}
			if (pass == SavePass::APPLY && kind == Kind::PATCH_CABLE && polarity.has_value()) {
				static_cast<ModControllableAudio*>(owner)->notePresetPatchCablePolarity(id, *polarity);
			}
		}
	}
	if (pass == SavePass::APPLY) {
		owner->presetValuesEstablished();
	}
	return Error::NONE;
}
} // namespace

PLACE_SDRAM_TEXT Error Output::captureSavedPreset(Song* song, Clip* clip, PresetSaveValues& saved) {
	// Held through every pass, so rebuilding a manager's patching can't fail once anything has changed.
	PatchingReservation reservation;
	auto capture = [&](SavePass pass) {
		Error error =
		    captureSavedManager(this, song, toModControllable(), &clip->paramManager, saved, pass, reservation);
		if (error != Error::NONE || type != OutputType::KIT) {
			return error;
		}
		auto* kit = static_cast<Kit*>(this);
		for (auto* drum = kit->firstDrum; drum != nullptr; drum = drum->next) {
			if (drum->type != DrumType::SOUND) {
				continue;
			}
			auto* row = static_cast<InstrumentClip*>(clip)->getNoteRowForDrum(drum);
			if (row == nullptr) {
				row = song->findNoteRowForDrum(kit, drum);
			}
			if (row != nullptr) {
				error = captureSavedManager(this, song, static_cast<SoundDrum*>(drum), &row->paramManager, saved, pass,
				                            reservation);
				if (error != Error::NONE) {
					return error;
				}
			}
		}
		return Error::NONE;
	};
	// Check every manager, of the clip and of each drum, then prepare everything, before rebasing anything.
	for (SavePass pass : {SavePass::CHECK, SavePass::PREPARE, SavePass::APPLY}) {
		Error error = capture(pass);
		if (error != Error::NONE) {
			return error;
		}
	}
	return Error::NONE;
}

PLACE_SDRAM_TEXT Error Output::captureSavedDrumPreset(Song* song, SoundDrum* drum, ParamManager* manager,
                                                      PresetSaveValues& saved) {
	PatchingReservation reservation;
	for (SavePass pass : {SavePass::CHECK, SavePass::PREPARE, SavePass::APPLY}) {
		Error error = captureSavedManager(this, song, drum, manager, saved, pass, reservation);
		if (error != Error::NONE) {
			return error;
		}
	}
	return Error::NONE;
}
