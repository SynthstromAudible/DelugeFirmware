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

#include "processing/players/param_reads.h"
#include "definitions_cxx.hpp"
import deluge.instruments.classic.audio.voicing;
#include "libdeluge/system.h"
#include "modulation/params/arp_param_set.h"
#include "modulation/params/param_manager.h"
#include "modulation/params/param_set.h"
#include "modulation/patch/compiled_routing.h"
#include "modulation/patch/patch_cable_set.h"
#include "processing/players/playing_value.h"
#include "storage/flash_storage.h"

import std.compat;
import deluge.note_devices.arp.params;
import deluge.instruments.classic.audio.matrix;

namespace deluge::players {

static_assert(instruments::classic::audio::voicing::param_view<ParamReads>); // what the synth's voices read of their
                                                                             // sound's params

std::array<uint8_t, 2> ParamReads::bend_ranges() const {
	const ExpressionParamSet* set = expression();
	// With no set, the device's default as it is now
	if (set == nullptr) {
		return {FlashStorage::defaultBendRange[BEND_RANGE_MAIN],
		        FlashStorage::defaultBendRange[BEND_RANGE_FINGER_LEVEL]};
	}
	return {set->bendRange(BEND_RANGE_MAIN), set->bendRange(BEND_RANGE_FINGER_LEVEL)};
}

// The played values are the player's where one plays the manager's sets, else the model's

int32_t ManagerReads::unpatched(int32_t p) const {
	return shownValue(*manager_->getUnpatchedParamSet(), p);
}

int32_t ManagerReads::patched(int32_t p) const {
	return shownValue(*manager_->getPatchedParamSet(), p);
}

int32_t ManagerReads::depth(int32_t c) const {
	const PatchCableSet& cables = *manager_->getPatchCableSet();
	return shownValue(cables, PatchCableSet::getParamId(cables.patchCables[c].destination, cables.patchCables[c].from));
}

uint8_t ManagerReads::usable_cables() const {
	return manager_->getPatchCableSet()->numUsablePatchCables;
}

note_devices::arp::params::Values ManagerReads::arp_values() const {
	const ArpParamSet* arp = manager_->getArpParamSet();
	if (arp == nullptr) {
		return {};
	}
	// One set of values: off the render, with the render held off while a player plays them (it moves them per block)
	std::optional<AudioExcludedSection> section;
	if (!onRenderTier() && arp->binding() != nullptr) {
		section.emplace();
	}
	note_devices::arp::params::Values values;
	for (std::size_t i = 0; i < note_devices::arp::params::kParamCount; i++) {
		values.words[i] = shownValue(*arp, static_cast<int32_t>(i));
	}
	return values;
}

bool ManagerReads::has_arp() const {
	return manager_->getArpParamSet() != nullptr;
}

const instruments::classic::audio::matrix::Program* ManagerReads::program() const {
	return manager_->getPatchCableSet()->program();
}

const instruments::classic::audio::matrix::RoutedDestination* ManagerReads::destination(int32_t p) const {
	return manager_->getPatchCableSet()->getDestinationForParam(p);
}

uint32_t ManagerReads::sources_patched(instruments::classic::audio::matrix::Scope scope) const {
	return manager_->getPatchCableSet()->sourcesPatchedToAnything(scope);
}

bool ManagerReads::contains_something(int32_t p, uint32_t neutral) const {
	PatchedParamSet& patched = *manager_->getPatchedParamSet();
	return patched.params[p].isAutomated(patched.playedLane(p))
	       || static_cast<uint32_t>(shownValue(patched, p)) != neutral;
}

bool ManagerReads::automated(int32_t p) const {
	PatchedParamSet& patched = *manager_->getPatchedParamSet();
	return patched.params[p].isAutomated(patched.playedLane(p));
}

bool ManagerReads::unpatched_automated(int32_t p) const {
	UnpatchedParamSet& unpatched = *manager_->getUnpatchedParamSet();
	return unpatched.params[p].isAutomated(unpatched.playedLane(p));
}

bool ManagerReads::unpatched_contains_something(int32_t p, uint32_t neutral) const {
	UnpatchedParamSet& unpatched = *manager_->getUnpatchedParamSet();
	return unpatched.params[p].isAutomated(unpatched.playedLane(p))
	       || static_cast<uint32_t>(shownValue(unpatched, p)) != neutral;
}

uint8_t ManagerReads::cable_index(PatchSource source, instruments::classic::patch::CableTarget target) const {
	return manager_->getPatchCableSet()->getPatchCableIndex(source, target);
}

const ExpressionParamSet* ManagerReads::expression() const {
	return manager_->getExpressionParamSet();
}

const instruments::classic::audio::matrix::RoutedDestination* destination_in(const modulation::CompiledRouting* routing,
                                                                             int32_t p) {
	if (routing == nullptr) {
		return nullptr;
	}
	const instruments::classic::audio::matrix::RoutedDestination* destinations =
	    routing->destinations(instruments::classic::audio::matrix::scope_at(static_cast<uint8_t>(p)));
	if (destinations == nullptr) {
		return nullptr;
	}
	const instruments::classic::patch::CableTarget target =
	    instruments::classic::patch::CableTarget::param(static_cast<uint8_t>(p));
	for (const instruments::classic::audio::matrix::RoutedDestination* destination = destinations;
	     destination->sources != 0; destination++) {
		if (destination->target == target) {
			return destination;
		}
	}
	return nullptr;
}

} // namespace deluge::players
