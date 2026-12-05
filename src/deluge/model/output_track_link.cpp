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

#include "hid/display/display.h"
#include "memory/general_memory_allocator.h"
#include "model/action/action.h"
#include "model/action/action_logger.h"
#include "model/consequence/consequence.h"
#include "model/output_parameter_visitors.h"
#include "modulation/automation/auto_param.h"
#include "modulation/midi/midi_param_collection.h"
#include "modulation/patch/patch_cable.h"
#include "modulation/patch/patch_cable_set.h"
#include <optional>
#include <span>
#include <utility>

namespace {
using deluge::modulation::params::Kind;

// A route's existence and polarity in one clip's or backup's patch cables.
struct RouteState {
	const PatchCableSet* cables;
	bool exists;
	Polarity polarity;
};

// Whether each clip and backup of an output has a route, and its polarity, at one moment. A recorded collection is
// compared, never dereferenced, so one freed since is skipped.
class RouteSnapshot {
public:
	RouteSnapshot() = default;
	RouteSnapshot(const RouteSnapshot&) = delete;
	RouteSnapshot& operator=(const RouteSnapshot&) = delete;
	RouteSnapshot(RouteSnapshot&&) = delete;
	RouteSnapshot& operator=(RouteSnapshot&&) = delete;
	~RouteSnapshot() { forget(); }

	// False if there's no memory for it, leaving it unknown.
	PLACE_SDRAM_TEXT bool take(Output* output, Song* song, ModControllable* owner, int32_t id) {
		forget();
		PatchSource source = PatchSource::NOT_AVAILABLE;
		ParamDescriptor destination;
		PatchCableSet::dissectParamId(id, &destination, &source);
		int32_t count = 0;
		static_cast<void>(visitOutputParameters(
		    output, song, owner, Kind::PATCH_CABLE, id,
		    [&](ModelStackWithParamId*, Clip*) {
			    ++count;
			    return Error::NONE;
		    },
		    true));
		if (count > 0) {
			states_ = static_cast<RouteState*>(GeneralMemoryAllocator::get().allocLowSpeed(sizeof(RouteState) * count));
			if (states_ == nullptr) {
				return false;
			}
		}
		static_cast<void>(visitOutputParameters(
		    output, song, owner, Kind::PATCH_CABLE, id,
		    [&](ModelStackWithParamId* stack, Clip*) {
			    if (count_ < count) {
				    auto* cables = static_cast<PatchCableSet*>(stack->paramCollection);
				    uint8_t c = cables->getPatchCableIndex(source, destination);
				    states_[count_++] = {.cables = cables,
				                         .exists = c != 255,
				                         .polarity = c != 255 ? cables->patchCables[c].polarity : Polarity::BIPOLAR};
			    }
			    return Error::NONE;
		    },
		    true));
		known_ = true;
		return true;
	}
	[[nodiscard]] bool known() const { return known_; }
	[[nodiscard]] const RouteState* find(const PatchCableSet* cables) const {
		for (const auto& state : std::span(states_, count_)) {
			if (state.cables == cables) {
				return &state;
			}
		}
		return nullptr;
	}
	void swap(RouteSnapshot& other) noexcept {
		std::swap(states_, other.states_);
		std::swap(count_, other.count_);
		std::swap(known_, other.known_);
	}

	void forget() {
		if (states_ != nullptr) {
			delugeDealloc(states_);
		}
		states_ = nullptr;
		count_ = 0;
		known_ = false;
	}

private:
	RouteState* states_{nullptr};
	int32_t count_{0};
	bool known_{false};
};

class PresetParamChange final : public Consequence {
public:
	Output* output;
	ModControllable* owner;
	Kind kind;
	int32_t id;
	int32_t value;
	// Moves every bound clip value too, when value can't hold the whole baseline after a rebase.
	int64_t offset_shift{0};
	// For a route: where the next revert restores it, as the clips and backups had it before this change's edits,
	// or before the last revert.
	RouteSnapshot routes;
	// While its action reverts: where the routes were before releaseAddedRoutes() deleted any.
	RouteSnapshot released_routes;
	bool released{false};
	// Reverted ahead of its turn, with the first change of its action to revert.
	bool reverted_early{false};
	// Which reservation has counted the deletions of the routes this change added.
	uint32_t deletions_counted{0};
	// For a route: its baseline's polarity, or none known, before and after the change. A route the edit creates gives
	// its baseline the polarity the edit chose. A revert gives back the other only while the baseline still has the
	// polarity the change left, so it leaves one a later edit, e.g. a preset save, set.
	std::optional<Polarity> baseline_polarity;
	std::optional<Polarity> baseline_polarity_after;
	PresetParamChange(Output* output, ModControllable* owner, Kind kind, int32_t id, int32_t value)
	    : output(output), owner(owner), kind(kind), id(id), value(value) {
		type = PRESET_PARAM_CHANGE;
	}
	PresetParamChange(const PresetParamChange&) = delete;
	PresetParamChange& operator=(const PresetParamChange&) = delete;
	PresetParamChange(PresetParamChange&&) = delete;
	PresetParamChange& operator=(PresetParamChange&&) = delete;
	~PresetParamChange() override = default;

	PLACE_SDRAM_TEXT Error revert(TimeType /*time*/, ModelStack* stack) override {
		Song* song = stack->song;
		if (reverted_early) {
			reverted_early = false;
			return Error::NONE;
		}
		// The changes still to revert follow this one. Each deletes the routes it added before any restores one,
		// so a route can take a slot another change of the action frees.
		for (Consequence* cons = this; cons != nullptr; cons = cons->next) {
			if (cons->type == PRESET_PARAM_CHANGE) {
				static_cast<PresetParamChange*>(cons)->releaseAddedRoutes(song);
			}
		}
		// Then each returning its route to zero reverts, freeing a baseline slot for one another restores.
		for (Consequence* cons = next; cons != nullptr; cons = cons->next) {
			auto* change = static_cast<PresetParamChange*>(cons);
			if (cons->type == PRESET_PARAM_CHANGE && change->kind == Kind::PATCH_CABLE && change->value == 0
			    && !change->reverted_early) {
				Error error = change->revertNow(song);
				if (error != Error::NONE) {
					return error;
				}
				change->reverted_early = true;
			}
		}
		return revertNow(song);
	}

	// Memory to rebuild the patching of every clip and backup this change gives a route to or takes one from, where
	// the snapshot and the current routes differ, and a free cable slot for each route it restores. The first change
	// of the action to revert deletes the routes it and every later change added before any restores one
	// (revert()), so those deletions are counted first, freeing their slots. The action holds the reservation until
	// all its changes have reverted.
	PLACE_SDRAM_TEXT bool reservePatching(TimeType /*time*/, ModelStack* model_stack,
	                                      PatchingReservation& reservation) override {
		// The first change of the action to reserve checks the whole action's shared strengths fit.
		if (deletions_counted != reservation.serial() && !baselineSlotsFit()) {
			return false;
		}
		for (Consequence* cons = this; cons != nullptr; cons = cons->next) {
			auto* change = static_cast<PresetParamChange*>(cons);
			if (cons->type == PRESET_PARAM_CHANGE && change->deletions_counted != reservation.serial()) {
				change->deletions_counted = reservation.serial();
				if (!change->reserveRoutes(model_stack->song, reservation, false)) {
					return false;
				}
			}
		}
		return reserveRoutes(model_stack->song, reservation, true);
	}

private:
	// Reserves, in every clip and backup where the snapshot and the current routes differ, either the routes the
	// change restores, each needing a free slot, or those releaseAddedRoutes() deletes, each freeing one.
	PLACE_SDRAM_TEXT bool reserveRoutes(Song* song, PatchingReservation& reservation, bool restored) const {
		if (kind != Kind::PATCH_CABLE) {
			return true;
		}
		if (!routes.known()) {
			return reserveUnsnapshottedRoutes(song, reservation, restored);
		}
		Error error = visitOutputParameters(
		    output, song, owner, kind, id,
		    [&](ModelStackWithParamId* stack, Clip*) {
			    auto* cables = static_cast<PatchCableSet*>(stack->paramCollection);
			    const RouteState* state = routes.find(cables);
			    auto* scalar = cables->getClipValueStorage(id);
			    if (state == nullptr || state->exists == (scalar != nullptr) || state->exists != restored) {
				    return Error::NONE;
			    }
			    if (restored) {
				    return reservation.addRoute(cables) ? Error::NONE : Error::INSUFFICIENT_RAM;
			    }
			    // As deleteAddedRoutes(): a route given an offset or automation since stays.
			    AutoParam* param = cables->getParam(id);
			    bool deletes = param != nullptr && scalar->getOffset() == 0 && !param->isAutomated();
			    return !deletes || reservation.removeRoute(cables) ? Error::NONE : Error::INSUFFICIENT_RAM;
		    },
		    true);
		return error == Error::NONE;
	}

	// Without a snapshot, reverting sets the value as a linked edit does (revertNow()). Restoring a value creates the
	// route in each clip and backup lacking it, needing a free slot there. Clearing one which has a shared strength
	// deletes the route from each clip it leaves without effect, before the action's later changes restore theirs, so
	// those slots count as free. Reserved here, as the linked edit checks too late, once undo has taken the action.
	PLACE_SDRAM_TEXT bool reserveUnsnapshottedRoutes(Song* song, PatchingReservation& reservation,
	                                                 bool restored) const {
		bool creates = value != 0 || offset_shift != 0;
		if (creates != restored) {
			return true;
		}
		if (!creates && *static_cast<ModControllableAudio*>(owner)->getPresetPatchCableValues().find(id) == 0) {
			return true;
		}
		Error error = visitOutputParameters(
		    output, song, owner, kind, id,
		    [&](ModelStackWithParamId* stack, Clip*) {
			    auto* cables = static_cast<PatchCableSet*>(stack->paramCollection);
			    auto* scalar = cables->getClipValueStorage(id);
			    if (creates) {
				    return scalar != nullptr || reservation.addRoute(cables) ? Error::NONE : Error::INSUFFICIENT_RAM;
			    }
			    AutoParam* param = scalar != nullptr ? cables->getParam(id) : nullptr;
			    bool deletes = param != nullptr && scalar->getOffset() == 0 && !param->isAutomated();
			    return !deletes || reservation.removeRoute(cables) ? Error::NONE : Error::INSUFFICIENT_RAM;
		    },
		    true);
		return error == Error::NONE;
	}

	// Whether the shared strengths the action's changes restore fit in their owners' tables. A route restored without
	// a slot of its own takes a free one, or reuses one at zero strength, including one a change of the action
	// returns to zero first (revert()), but not one another change restores.
	[[nodiscard]] PLACE_SDRAM_TEXT bool baselineSlotsFit() const {
		auto changes = [&](auto&& visit) {
			for (Consequence const* cons = this; cons != nullptr; cons = cons->next) {
				auto const* change = static_cast<PresetParamChange const*>(cons);
				if (cons->type == PRESET_PARAM_CHANGE && change->kind == Kind::PATCH_CABLE) {
					visit(*change);
				}
			}
		};
		bool fits = true;
		changes([&](PresetParamChange const& of_owner) {
			auto const& table = static_cast<ModControllableAudio*>(of_owner.owner)->getPresetPatchCableValues();
			auto restores = [&](uint32_t route) {
				bool found = false;
				changes([&](PresetParamChange const& change) {
					found = found
					        || (change.owner == of_owner.owner && std::bit_cast<uint32_t>(change.id) == route
					            && (change.value != 0 || change.offset_shift != 0));
				});
				return found;
			};
			int32_t available = kMaxNumPatchCables - table.count;
			for (auto const& entry : std::span(table.entries).first(table.count)) {
				bool zeroed = false;
				changes([&](PresetParamChange const& change) {
					zeroed = zeroed
					         || (change.owner == of_owner.owner && std::bit_cast<uint32_t>(change.id) == entry.id
					             && change.value == 0 && change.offset_shift == 0);
				});
				available += static_cast<int32_t>((entry.value == 0 || zeroed) && !restores(entry.id));
			}
			int32_t needed = 0;
			changes([&](PresetParamChange const& change) {
				needed += static_cast<int32_t>(change.owner == of_owner.owner
				                               && (change.value != 0 || change.offset_shift != 0)
				                               && table.find(change.id) == &PatchCablePresetValues::zero);
			});
			fits = fits && needed <= available;
		});
		return fits;
	}

	PLACE_SDRAM_TEXT Error revertNow(Song* song) {
		released = false;
		RouteSnapshot now;
		now.swap(released_routes);
		auto* preset = owner->getPresetValueStorage(kind, id);
		if (preset == nullptr && kind == Kind::PATCH_CABLE) {
			// Later edits can have reused the route's baseline slot. Reclaim a zero one, as the edit would.
			preset = static_cast<ModControllableAudio*>(owner)->reuseZeroPresetPatchCable(song, id);
		}
		if (preset == nullptr && kind != Kind::PATCH_CABLE) {
			return Error::INSUFFICIENT_RAM;
		}
		int32_t previous = preset != nullptr ? *preset : 0;
		// The baseline's polarity first, which routes the revert creates take.
		bool polarity_swapped = swapBaselinePolarity();
		if (kind != Kind::PATCH_CABLE || preset == nullptr || !routes.known()) {
			// Without a snapshot, the linked edit creates the route wherever it's missing. Later reverts do the
			// same.
			Error error = output->setPresetParameter(song, owner, kind, id, value, false, offset_shift);
			if (error == Error::NONE) {
				value = previous;
				offset_shift = -offset_shift;
				routes.forget();
			}
			else if (polarity_swapped) {
				swapBaselinePolarity();
			}
			return error;
		}
		bool patching_changed = false;
		Error error = restoreRoutes(song, *preset, patching_changed);
		if (error != Error::NONE) {
			if (polarity_swapped) {
				swapBaselinePolarity();
			}
			return error;
		}
		if (value != previous || offset_shift != 0) {
			error = output->applyPresetParameter(song, owner, kind, id, preset, value, offset_shift);
		}
		else if (patching_changed) {
			// Nothing announces a route created, or given back its polarity, without its baseline moving.
			output->recalculateActivePatching(song, owner, id);
		}
		if (now.known()) {
			routes.swap(now);
		}
		else {
			// Without memory to note the routes for redo, it creates the route wherever it's missing.
			routes.forget();
		}
		value = previous;
		offset_shift = -offset_shift;
		return error;
	}

	// Gives the baseline the polarity it had on the change's other side, if it still has the one the change left.
	PLACE_SDRAM_TEXT bool swapBaselinePolarity() {
		if (kind != Kind::PATCH_CABLE) {
			return false;
		}
		auto* audio = static_cast<ModControllableAudio*>(owner);
		if (audio->getPresetPatchCableValues().polarity(id) != baseline_polarity_after) {
			return false;
		}
		audio->restorePresetPatchCablePolarity(id, baseline_polarity);
		std::swap(baseline_polarity, baseline_polarity_after);
		return true;
	}

	// Notes for redo where the routes are, then deletes each route the snapshot lacks, if nothing has given it an
	// offset or automation since. Without memory for the note, it still deletes them.
	PLACE_SDRAM_TEXT void releaseAddedRoutes(Song* song) {
		if (released || kind != Kind::PATCH_CABLE || !routes.known()) {
			return;
		}
		released = true;
		static_cast<void>(released_routes.take(output, song, owner, id));
		deleteAddedRoutes(song);
	}

	// Before the baseline changes, as a linked edit creates routes: recreate each route the snapshot has where it's
	// missing, and give each route the snapshot has its polarity, which deleting and recreating it within the change
	// can have reset. Checked first, so a failure creates none.
	PLACE_SDRAM_TEXT Error restoreRoutes(Song* song, int32_t baseline, bool& patching_changed) const {
		auto missing = [&](PatchCableSet* cables) {
			const RouteState* state = routes.find(cables);
			return state != nullptr && state->exists && cables->getClipValueStorage(id) == nullptr ? state : nullptr;
		};
		// Room and memory for each route first, so a failure creates none.
		PatchingReservation reservation;
		Error error = visitOutputParameters(
		    output, song, owner, kind, id,
		    [&](ModelStackWithParamId* stack, Clip*) {
			    auto* cables = static_cast<PatchCableSet*>(stack->paramCollection);
			    if (missing(cables) == nullptr) {
				    return Error::NONE;
			    }
			    bool room = cables->numPatchCables < kMaxNumPatchCables && reservation.add(cables);
			    return room ? Error::NONE : Error::INSUFFICIENT_RAM;
		    },
		    true);
		if (error != Error::NONE) {
			return error;
		}
		PatchSource source = PatchSource::NOT_AVAILABLE;
		ParamDescriptor destination;
		PatchCableSet::dissectParamId(id, &destination, &source);
		return visitOutputParameters(
		    output, song, owner, kind, id,
		    [&](ModelStackWithParamId* stack, Clip*) {
			    auto* cables = static_cast<PatchCableSet*>(stack->paramCollection);
			    // As a linked edit does: a route which kept a local offset follows a baseline slot reclaimed for it.
			    owner->bindPresetValues(stack->paramManager);
			    const RouteState* state = routes.find(cables);
			    if (state == nullptr || !state->exists) {
				    return Error::NONE;
			    }
			    if (missing(cables) != nullptr) {
				    if (cables->getAutoParamFromId(stack, true)->autoParam == nullptr) {
					    return Error::INSUFFICIENT_RAM;
				    }
				    cables->getClipValueStorage(id)->setValue(baseline);
				    patching_changed = true;
			    }
			    uint8_t c = cables->getPatchCableIndex(source, destination);
			    if (c != 255 && cables->patchCables[c].polarity != state->polarity) {
				    // Rendering reads the polarity directly, so no patching setup is needed, but an active clip's
				    // sound recalculates its patching to the route.
				    cables->patchCables[c].polarity = state->polarity;
				    patching_changed = true;
			    }
			    return Error::NONE;
		    },
		    true);
	}
	PLACE_SDRAM_TEXT void deleteAddedRoutes(Song* song) const {
		auto added = [&](PatchCableSet* cables) {
			const RouteState* state = routes.find(cables);
			auto* scalar = cables->getClipValueStorage(id);
			AutoParam* param = scalar != nullptr ? cables->getParam(id) : nullptr;
			return state != nullptr && !state->exists && param != nullptr && scalar->getOffset() == 0
			       && !param->isAutomated();
		};
		static_cast<void>(
		    visitOutputParameters(output, song, owner, kind, id, [&](ModelStackWithParamId* stack, Clip*) {
			    auto* cables = static_cast<PatchCableSet*>(stack->paramCollection);
			    if (added(cables)) {
				    cables->deleteRoute(stack, id);
			    }
			    return Error::NONE;
		    }));
		PatchSource source = PatchSource::NOT_AVAILABLE;
		ParamDescriptor destination;
		PatchCableSet::dissectParamId(id, &destination, &source);
		// A backup isn't playing, so deleting its route needs no patching recalculated for a sound.
		static_cast<void>(visitBackedUpParameters(song, owner, kind, id, [&](ModelStackWithParamId* stack, Clip*) {
			auto* cables = static_cast<PatchCableSet*>(stack->paramCollection);
			if (added(cables)) {
				std::array<char, MODEL_STACK_MAX_SIZE> memory{};
				copyModelStack(memory.data(), stack, sizeof(ModelStackWithParamCollection));
				// NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)
				cables->deletePatchCable(reinterpret_cast<ModelStackWithParamCollection*>(memory.data()),
				                         cables->getPatchCableIndex(source, destination));
			}
			return Error::NONE;
		}));
	}
};

// The undo record of a linked edit, joining one already in the open action. A new one notes, before the edit,
// where its route is.
PLACE_SDRAM_TEXT PresetParamChange* recordPresetChange(Output* output, Song* song, ModControllable* owner, Kind kind,
                                                       int32_t id, int32_t previous) {
	Action* action = actionLogger.getParameterChangeAction(ActionOrigin::LINKED_PARAMETER_MENU);
	if (action == nullptr) {
		return nullptr;
	}
	for (auto* cons = action->firstConsequence; cons != nullptr; cons = cons->next) {
		if (cons->type != Consequence::PRESET_PARAM_CHANGE) {
			continue;
		}
		auto* change = static_cast<PresetParamChange*>(cons);
		if (change->output == output && change->owner == owner && change->kind == kind && change->id == id) {
			return change;
		}
	}
	void* memory = GeneralMemoryAllocator::get().allocLowSpeed(sizeof(PresetParamChange));
	if (memory == nullptr) {
		return nullptr;
	}
	// Ownership passes to the action, which destroys and deallocates the consequence.
	// NOLINTNEXTLINE(cppcoreguidelines-owning-memory)
	auto* change = new (memory) PresetParamChange(output, owner, kind, id, previous);
	if (kind == Kind::PATCH_CABLE) {
		// Without memory for it, undo creates the route wherever it's missing.
		static_cast<void>(change->routes.take(output, song, owner, id));
		change->baseline_polarity = static_cast<ModControllableAudio*>(owner)->getPresetPatchCableValues().polarity(id);
		change->baseline_polarity_after = change->baseline_polarity;
	}
	action->addConsequence(change);
	return change;
}
// Creating a route fails only where a clip's cables are full. Checked for every clip first, so a
// failure leaves no new route in earlier clips.
PLACE_SDRAM_TEXT bool cablesHaveRoomFor(Output* output, Song* song, ModControllable* owner, int32_t id) {
	Error error = visitOutputParameters(
	    output, song, owner, Kind::PATCH_CABLE, id,
	    [&](ModelStackWithParamId* stack, Clip*) {
		    auto* cables = static_cast<PatchCableSet*>(stack->paramCollection);
		    bool full = cables->getClipValueStorage(id) == nullptr && cables->numPatchCables >= kMaxNumPatchCables;
		    return full ? Error::INSUFFICIENT_RAM : Error::NONE;
	    },
	    true);
	return error == Error::NONE;
}
// Reserves patching for every clip and backup lacking the route, so creating it in each can't fail midway for memory.
PLACE_SDRAM_TEXT bool reserveRoutePatching(PatchingReservation& reservation, Output* output, Song* song,
                                           ModControllable* owner, int32_t id) {
	Error error = visitOutputParameters(
	    output, song, owner, Kind::PATCH_CABLE, id,
	    [&](ModelStackWithParamId* stack, Clip*) {
		    auto* cables = static_cast<PatchCableSet*>(stack->paramCollection);
		    bool reserved = cables->getClipValueStorage(id) != nullptr || reservation.add(cables);
		    return reserved ? Error::NONE : Error::INSUFFICIENT_RAM;
	    },
	    true);
	return error == Error::NONE;
}
// Memory to rebuild the patching of each clip and backup whose route a linked clear deletes: one without an offset
// or automation, which a zero baseline leaves without effect.
PLACE_SDRAM_TEXT bool reserveClearedRoutePatching(PatchingReservation& reservation, Output* output, Song* song,
                                                  ModControllable* owner, int32_t id) {
	Error error = visitOutputParameters(
	    output, song, owner, Kind::PATCH_CABLE, id,
	    [&](ModelStackWithParamId* stack, Clip*) {
		    auto* cables = static_cast<PatchCableSet*>(stack->paramCollection);
		    auto* scalar = cables->getClipValueStorage(id);
		    AutoParam* param = scalar != nullptr ? cables->getParam(id) : nullptr;
		    bool deletes = param != nullptr && scalar->getOffset() == 0 && !param->isAutomated();
		    return !deletes || reservation.add(cables) ? Error::NONE : Error::INSUFFICIENT_RAM;
	    },
	    true);
	return error == Error::NONE;
}
// For a linked edit of a route: each clip lacking the route needs a cable slot, and memory to rebuild its patching,
// checked for all of them first so a failure leaves no clip with a new route. Clearing the route deletes it from each
// clip it leaves without effect, which rebuilds those clips' patching, so that's reserved first too, so the clear
// deletes it from all or none.
PLACE_SDRAM_TEXT bool reserveRouteEdit(PatchingReservation& reservation, Output* output, Song* song,
                                       ModControllable* owner, int32_t id, bool materialize, bool clears) {
	if (materialize
	    && (!cablesHaveRoomFor(output, song, owner, id)
	        || !reserveRoutePatching(reservation, output, song, owner, id))) {
		return false;
	}
	return !clears || reserveClearedRoutePatching(reservation, output, song, owner, id);
}
// Whether any clip or backup lacks the parameter, so a linked edit would create it.
PLACE_SDRAM_TEXT bool anyLacks(Output* output, Song* song, ModControllable* owner, Kind kind, int32_t id) {
	Error error = visitOutputParameters(
	    output, song, owner, kind, id,
	    [&](ModelStackWithParamId* stack, Clip*) {
		    return stack->paramCollection->getClipValueStorage(id) == nullptr ? Error::RESULT_TAG_UNUSED : Error::NONE;
	    },
	    true);
	return error != Error::NONE;
}
// Binds each clip and backup of the output not bound to the owner's baselines, and every one while those may be late,
// as an earlier bind failed for memory. A baseline not known yet is captured from the first clip's value, as on load.
// False without memory for them.
PLACE_SDRAM_TEXT bool bindUnboundPresetValues(Output* output, Song* song, ModControllable* owner, Kind kind,
                                              int32_t id) {
	Error error = visitOutputParameters(
	    output, song, owner, kind, id,
	    [&](ModelStackWithParamId* stack, Clip*) {
		    // An owner without baselines counts its managers as bound, as a launch shouldn't allocate them, but one
		    // whose bind failed is missing baselines it should have.
		    bool bound = (!owner->presetValuesMayBeLate() && owner->isBoundToPresetValues(stack->paramManager))
		                 || owner->bindPresetValues(stack->paramManager);
		    return bound ? Error::NONE : Error::INSUFFICIENT_RAM;
	    },
	    true);
	return error == Error::NONE;
}
// Gives a route its polarity, if the set has it and its source has one. Rendering reads the polarity directly, so no
// patching setup is needed.
PLACE_SDRAM_TEXT void setRoutePolarity(PatchCableSet* cables, int32_t id, Polarity polarity) {
	PatchSource source = PatchSource::NOT_AVAILABLE;
	ParamDescriptor destination;
	PatchCableSet::dissectParamId(id, &destination, &source);
	uint8_t c = cables->getPatchCableIndex(source, destination);
	if (c != 255 && PatchCable::hasPolarity(source)) {
		cables->patchCables[c].polarity = polarity;
	}
}

// Visit both session and arrangement clips, including the matching drum row when the baseline belongs to a sound
// within a kit, and the owner's backed-up managers, which a restored kit row or instrument uses. Materialize missing
// dynamic parameters there before the shared value changes. New entries inherit the old baseline with no local
// adjustment.
// NOLINTNEXTLINE(readability-function-cognitive-complexity)
PLACE_SDRAM_TEXT Error materializeOutputParameter(Output* output, Song* song, ModControllable* owner, Kind kind,
                                                  int32_t id, int32_t baseline, bool materialize) {
	if (kind == Kind::MIDI && materialize) {
		// Room first in every manager lacking the CC, so running out of memory creates it in none.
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
	// A route created takes the polarity the edit gives it, or else its baseline's, which a reset recreating it gives
	// it too. The baseline then keeps the polarity the edit gave it.
	std::optional<Polarity> polarity = Output::CreatedRoutePolarity::current();
	bool chosen = polarity.has_value();
	if (kind == Kind::PATCH_CABLE && !chosen) {
		polarity = static_cast<ModControllableAudio*>(owner)->getPresetPatchCableValues().polarity(id);
	}
	bool created = false;
	// Routes and MIDI CCs come and go; a fixed parameter is in every manager, bound with the rest of its set.
	bool dynamic = kind == Kind::PATCH_CABLE || kind == Kind::MIDI;
	Error error = visitOutputParameters(
	    output, song, owner, kind, id,
	    [&](ModelStackWithParamId* stack, Clip*) -> Error {
		    // A route a clip created on its own is bound to a zero baseline until its baseline slot exists, so a
		    // dynamic parameter's manager binds again. A fixed one's binds only if it isn't bound, e.g. on the output's
		    // first edit, whose baselines were allocated after bindUnboundPresetValues() looked: binding walks every
		    // parameter and route of the manager, on every knob detent or incoming CC.
		    if (dynamic || !owner->isBoundToPresetValues(stack->paramManager)) {
			    owner->bindPresetValues(stack->paramManager);
		    }
		    if (!dynamic) {
			    return Error::NONE;
		    }
		    auto* collection = stack->paramCollection;
		    bool existed = collection->getClipValueStorage(id) != nullptr;
		    if (!existed && !materialize) {
			    return Error::NONE;
		    }
		    auto* param = collection->getAutoParamFromId(stack, true)->autoParam;
		    if (param == nullptr) {
			    return Error::INSUFFICIENT_RAM;
		    }
		    if (!existed) {
			    collection->getClipValueStorage(id)->setValue(baseline);
			    created = true;
			    if (kind == Kind::PATCH_CABLE && polarity.has_value()) {
				    setRoutePolarity(static_cast<PatchCableSet*>(collection), id, *polarity);
			    }
		    }
		    return Error::NONE;
	    },
	    true);
	if (error == Error::NONE && kind == Kind::PATCH_CABLE && created && chosen) {
		static_cast<ModControllableAudio*>(owner)->notePresetPatchCablePolarity(id, *polarity);
	}
	return error;
}
} // namespace

PLACE_SDRAM_TEXT std::optional<Polarity> Output::CreatedRoutePolarity::current() {
	for (CreatedRoutePolarity* scope = active_scope; scope != nullptr; scope = scope->outer_) {
		if (scope->edited_ == nullptr) {
			return scope->chosen_;
		}
		if (std::optional<Polarity> polarity = scope->edited_->routePolarity(scope->id_)) {
			return polarity;
		}
	}
	return std::nullopt;
}

PLACE_SDRAM_TEXT bool Output::linkedEditCreatesRoute(ModelStackWithParamId const* modelStack, bool region) {
	auto* collection = modelStack->paramCollection;
	return !region && collection != nullptr
	       && (collection->getParamKind() == Kind::PATCH_CABLE || collection->getParamKind() == Kind::MIDI)
	       && collection->getClipValueStorage(modelStack->paramId) == nullptr
	       && ParamCollection::getLinkedOutput(modelStack) != nullptr;
}

PLACE_SDRAM_TEXT Error Output::recallLinkedRoute(ModelStackWithParamId const* modelStack) {
	auto* collection = modelStack->paramCollection;
	Output* output = ParamCollection::getLinkedOutput(modelStack);
	if (output == nullptr || collection == nullptr || collection->getParamKind() != Kind::PATCH_CABLE) {
		return Error::NONE;
	}
	auto* owner = static_cast<ModControllableAudio*>(modelStack->modControllable);
	int32_t value = *owner->getPresetPatchCableValues().find(modelStack->paramId);
	if (value == 0 || !anyLacks(output, modelStack->song, owner, Kind::PATCH_CABLE, modelStack->paramId)) {
		return Error::NONE;
	}
	// As any linked edit of a route the edited clip has, the routes it recreates take that route's polarity.
	CreatedRoutePolarity polarity(static_cast<PatchCableSet*>(collection), modelStack->paramId);
	return output->setPresetParameter(modelStack->song, owner, Kind::PATCH_CABLE, modelStack->paramId, value);
}

PLACE_SDRAM_TEXT bool Output::linkedRoutesFit(ModelStackWithThreeMainThings const* modelStack,
                                              std::span<const int32_t> ids, PatchCableSet const* emptied,
                                              PatchingReservation& reservation) {
	Output* output = ParamCollection::getLinkedOutput(modelStack);
	if (output == nullptr || modelStack->modControllable == nullptr) {
		return true;
	}
	// The first edit binds every clip to the baselines, which a bind that failed for memory leaves to capture then.
	// Capture them now, so the routes they fill the table with are counted, and so a template adding no routes
	// can't fail its linked parameter edits for memory after changing anything.
	if (!bindUnboundPresetValues(output, modelStack->song, modelStack->modControllable, Kind::PATCH_CABLE,
	                             ids.empty() ? 0 : ids.front())) {
		return false;
	}
	if (ids.empty()) {
		return true;
	}
	// A shared strength needs a baseline slot too: the route's own, a free one, or a zero one another route gives up.
	// Deleting the edited clip's cables frees none.
	const PatchCablePresetValues& baselines =
	    static_cast<ModControllableAudio*>(modelStack->modControllable)->getPresetPatchCableValues();
	auto listed = [&](uint32_t id) { return std::ranges::find(ids, static_cast<int32_t>(id)) != ids.end(); };
	int32_t slots = kMaxNumPatchCables - baselines.count;
	for (const auto& entry : std::span(baselines.entries).first(baselines.count)) {
		slots += static_cast<int32_t>(entry.value == 0 && !listed(entry.id));
	}
	for (int32_t id : ids) {
		slots -= static_cast<int32_t>(baselines.find(id) == &PatchCablePresetValues::zero);
	}
	if (slots < 0) {
		return false;
	}
	// Every route goes to the same clips and backups, so one visit checks them all.
	Error error = visitOutputParameters(
	    output, modelStack->song, modelStack->modControllable, Kind::PATCH_CABLE, ids.front(),
	    [&](ModelStackWithParamId* stack, Clip*) {
		    auto* cables = static_cast<PatchCableSet*>(stack->paramCollection);
		    bool empties = cables == emptied;
		    int32_t needed = 0;
		    for (int32_t id : ids) {
			    needed += static_cast<int32_t>(empties || cables->getClipValueStorage(id) == nullptr);
		    }
		    int32_t used = empties ? 0 : cables->numPatchCables;
		    bool fits = needed == 0 || (used + needed <= kMaxNumPatchCables && reservation.add(cables));
		    return fits ? Error::NONE : Error::INSUFFICIENT_RAM;
	    },
	    true);
	return error == Error::NONE;
}

PLACE_SDRAM_TEXT void Output::rebasePresetHistory(ModControllable* owner, Kind kind, int32_t id, int64_t difference) {
	// Both undo and redo records restore an absolute baseline.
	for (Action* list : actionLogger.firstAction) {
		for (Action* action = list; action != nullptr; action = action->nextAction) {
			for (auto* cons = action->firstConsequence; cons != nullptr; cons = cons->next) {
				if (cons->type != Consequence::PRESET_PARAM_CHANGE) {
					continue;
				}
				auto* change = static_cast<PresetParamChange*>(cons);
				if (change->output == this && change->owner == owner && change->kind == kind && change->id == id) {
					int64_t target = int64_t{change->value} + change->offset_shift + difference;
					change->value = ClipParamValue::resolve(target);
					change->offset_shift = target - change->value;
				}
			}
		}
	}
}

namespace {
// MIDI input waiting for a song's write to finish (Output::SongWrite), allocated when the first arrives. A controller
// swept throughout a long write sends a few hundred messages; past this many, later ones are dropped and reported.
constexpr int32_t kMaxWaitingInputs = 1024;
Output::SongWrite::WaitingInput* waiting_inputs = nullptr;
int32_t num_waiting_inputs = 0;
bool waiting_inputs_overflowed = false;
} // namespace

PLACE_SDRAM_TEXT Output::SongWrite::SongWrite(Song* song) {
	writing_song = song;
	num_waiting_inputs = 0;
	waiting_inputs_overflowed = false;
}

// NOLINTNEXTLINE(bugprone-exception-escape)
PLACE_SDRAM_TEXT Output::SongWrite::~SongWrite() {
	writing_song = nullptr;
	// Handled in the order received, as if each had just arrived. The save screen is still the current UI, so the
	// action logger is told (replaying()) to take their undo records all the same.
	replaying_ = true;
	for (const WaitingInput& input : std::span(waiting_inputs, num_waiting_inputs)) {
		replayParameterInput(input);
	}
	replaying_ = false;
	num_waiting_inputs = 0;
	if (waiting_inputs != nullptr) {
		delugeDealloc(waiting_inputs);
		waiting_inputs = nullptr;
	}
	if (waiting_inputs_overflowed) {
		display->displayError(Error::INSUFFICIENT_RAM);
	}
}

PLACE_SDRAM_TEXT void Output::SongWrite::addArrangementOnlyClip(Song* song, Clip* clip) {
	int32_t index = (writing_song == song) ? song->arrangementOnlyClips.getNumElements() : 0;
	if (song->arrangementOnlyClips.insertClipAtIndex(clip, index) == Error::NONE) {
		clip->indexForSaving = index;
	}
}

PLACE_SDRAM_TEXT bool Output::SongWrite::waitForParameterInput(TimelineCounter const* timelineCounter) {
	if (replaying_) {
		// A message is replayed to every destination, but one which records handled it as it arrived.
		return ParamCollection::recordsAutomation(timelineCounter);
	}
	if (!writing() || ParamCollection::recordsAutomation(timelineCounter)) {
		return false;
	}
	wanted_ = true;
	return true;
}

PLACE_SDRAM_TEXT void Output::SongWrite::beginInput() {
	wanted_ = false;
	handling_input_ = true;
}

PLACE_SDRAM_TEXT void Output::SongWrite::endInput(const WaitingInput& input) {
	handling_input_ = false;
	if (!wanted_ || !writing()) {
		return;
	}
	wanted_ = false;
	if (waiting_inputs == nullptr) {
		waiting_inputs = static_cast<WaitingInput*>(
		    GeneralMemoryAllocator::get().allocLowSpeed(sizeof(WaitingInput) * kMaxWaitingInputs));
	}
	if (waiting_inputs == nullptr || num_waiting_inputs == kMaxWaitingInputs) {
		waiting_inputs_overflowed = true;
		return;
	}
	waiting_inputs[num_waiting_inputs++] = input;
}

// NOLINTNEXTLINE(readability-function-cognitive-complexity)
PLACE_SDRAM_TEXT Error Output::setPresetParameter(Song* song, ModControllable* owner, Kind kind, int32_t id,
                                                  int32_t value, bool recordUndo, int64_t offset_shift) {
	if (owner == nullptr) {
		return Error::NONE;
	}
	// The MIDI input a write services waits for it to finish (Output::SongWrite), and the other controls for the card
	// routine to end, so no user's edit should get here while a song is written. One that did could leave the clips
	// written before and after it disagreeing, so it's refused. Reverts, which pass no undo record, can't happen during
	// a write.
	if (recordUndo && offset_shift == 0 && SongWrite::writing()) [[unlikely]] {
		return Error::UNSPECIFIED;
	}
	// The edit reads the baseline it replaces, which undo restores, so a clip a bind failed for, e.g. on load, binds
	// first, capturing it. Every clip binds again once the parameter has a baseline slot, below.
	if (!bindUnboundPresetValues(this, song, owner, kind, id)) {
		return Error::INSUFFICIENT_RAM;
	}
	// A clip without the route already follows a zero baseline, so it needs no new route.
	bool materialize = kind != Kind::PATCH_CABLE || value != 0 || offset_shift != 0;
	if (!materialize
	    && static_cast<ModControllableAudio*>(owner)->getPresetPatchCableValues().find(id)
	           == &PatchCablePresetValues::zero) {
		// A route without a baseline slot already has a zero baseline, so clearing it needs no slot.
		return Error::NONE;
	}
	PatchingReservation reservation;
	if (kind == Kind::PATCH_CABLE
	    && !reserveRouteEdit(reservation, this, song, owner, id, materialize, value == 0 && offset_shift == 0)) {
		return Error::INSUFFICIENT_RAM;
	}
	auto* preset = owner->getPresetValueStorage(kind, id);
	if (preset == nullptr && kind == Kind::PATCH_CABLE) {
		preset = static_cast<ModControllableAudio*>(owner)->reuseZeroPresetPatchCable(song, id);
	}
	if (preset == nullptr) {
		return Error::INSUFFICIENT_RAM;
	}
	int32_t previous = *preset;
	bool unchanged = previous == value && offset_shift == 0;
	// A clip can lack a MIDI CC or route whose baseline is unchanged, e.g. a sound template removed it. The edit
	// still creates those, so it does nothing only if none is missing.
	bool creates_missing = (kind == Kind::MIDI || kind == Kind::PATCH_CABLE) && materialize;
	if (unchanged && !(creates_missing && anyLacks(this, song, owner, kind, id))) {
		return Error::NONE;
	}
	// A route's change is recorded before creating anything, so undo knows where the route was. Other changes are
	// recorded once their CCs exist, so an edit without memory for them leaves the redo history. Creating MIDI CCs
	// isn't undone.
	PresetParamChange* change = nullptr;
	if (recordUndo && kind == Kind::PATCH_CABLE) {
		change = recordPresetChange(this, song, owner, kind, id, previous);
	}
	Error error = materializeOutputParameter(this, song, owner, kind, id, previous, materialize);
	if (change != nullptr) {
		// Creating the route can have given its baseline the polarity the edit chose.
		change->baseline_polarity_after =
		    static_cast<ModControllableAudio*>(owner)->getPresetPatchCableValues().polarity(id);
	}
	if (error == Error::NONE && recordUndo && kind != Kind::PATCH_CABLE && !unchanged) {
		static_cast<void>(recordPresetChange(this, song, owner, kind, id, previous));
	}
	if (error != Error::NONE || unchanged) {
		if (error == Error::NONE && kind == Kind::PATCH_CABLE) {
			recalculateActivePatching(song, owner, id);
		}
		return error;
	}
	return applyPresetParameter(song, owner, kind, id, preset, value, offset_shift);
}

PLACE_SDRAM_TEXT Error Output::applyPresetParameter(Song* song, ModControllable* owner, Kind kind, int32_t id,
                                                    int32_t* preset, int32_t value, int64_t offset_shift) {
	int32_t previous = *preset;
	if (offset_shift != 0) {
		shiftPresetOffsets(song, kind, id, preset, offset_shift);
	}
	*preset = value;
	parameterBaselinesChanged();
	Error error = announcePresetParameterChange(song, owner, kind, id, previous, nullptr, offset_shift);
	if (kind == Kind::PATCH_CABLE && value == 0) {
		deleteEmptyBackedUpRoutes(song, owner, id);
	}
	return error;
}
