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

#include "model/fx/effects_owner.h"
#include "definitions_cxx.hpp"
#include "effects/plugin.h"
#include "effects/state.h"
#include "effects/words.h"
#include "instruments/classic/state_access.h"
#include "libdeluge/system.h" // AudioExcludedSection
#include "model/fx/stutter_gesture.h"
#include "model/mod_controllable/delay_type.h"
#include "model/song/song.h"
#include "processing/sound/sound.h"
#include "project/chain_writer.h"
#include "project/fx_chain.h"
#include "util/structural_edit_probe.h"

#include <cstddef>
#include <optional>

namespace deluge::model {

void projectEffects(EffectsOwner owner) {
	const effects::DelayState& delay = owner.effects().delay;
	const std::size_t delayReserve = (delay.type != effects::DelayType::Off && currentSong != nullptr)
	                                     ? delayReserveFrames(*currentSong, *owner.core, delay, owner.sound != nullptr)
	                                     : 0;
	owner.binding->project(*owner.core, delayReserve,
	                       owner.view != nullptr ? std::optional{owner.view->modFXParam()} : std::nullopt);
}

void storeEffects(EffectsOwner owner, const effects::EffectStates& next) {
	// A bound owner's effects are its record's: written through the record's owner, and bound again where the write
	// left them
	if (owner.binding->bound() && owner.sound != nullptr) {
		const ::Sound::RecordWriter record = owner.sound->writeRecord();
		effects::EffectStates& effects = instruments::classic::sound_effects(record.state());
		effects = next;
		owner.binding->bind(&effects);
	}
	else if (std::optional<project::ChainWriter> chain =
	             owner.binding->bound() && owner.view != nullptr ? owner.view->writeChain() : std::nullopt) {
		effects::EffectStates* effects = chain->chain().effects.as<effects::DelugeEffects>();
		*effects = next;
		owner.binding->bind(effects);
	}
	else {
		owner.binding->store(next);
	}
	projectEffects(owner);
}

void bindEffects(EffectsOwner owner, const effects::EffectStates* record) {
	owner.binding->bind(record);
	projectEffects(owner);
}

void followChainRecord(EffectsOwner owner) {
	const project::FxChain* chain = owner.view != nullptr ? owner.view->bound() : nullptr;
	const effects::EffectStates* held = chain != nullptr ? chain->effects.as<effects::DelugeEffects>() : nullptr;
	if (held != nullptr && &owner.effects() != held) {
		bindEffects(owner, held);
	}
}

void setChainView(EffectsOwner owner, ModFXParam param, FilterType type) {
	owner.view->write(param, type);
	// A write behind a step that holds the owner's record copied the chain's part: the binding follows the live one
	followChainRecord(owner);
	projectEffects(owner);
}

void bindChain(EffectsOwner owner, project::Song& model, project::ChainAddress address) {
	if (owner.view->model() == &model && owner.view->address() == address) {
		return;
	}
	if (model.resolveChain(address) == nullptr) {
		return;
	}
	const effects::EffectStates played = owner.effects();
	owner.view->bind(model, address);
	std::optional<project::ChainWriter> chain = owner.view->writeChain();
	chain->chain().effects = plugin::StateHandle::of<effects::DelugeEffects>(played);
	bindEffects(owner, chain->chain().effects.as<effects::DelugeEffects>());
}

void unbindChain(EffectsOwner owner) {
	if (owner.view->model() == nullptr) {
		return;
	}
	owner.view->unbind();
	bindEffects(owner, nullptr); // copies the record's effects in
}

void clearModFXMemory(EffectsOwner owner) {
	const ModFxType type = owner.binding->renderEffects().mod_fx.type;
	if (type == ModFxType::Grain) {
		owner.core->granular().clear();
	}
	else if (type != ModFxType::None) {
		owner.core->mod_fx().clear_memory();
	}
}

void chainWontRender(EffectsOwner owner) {
	{
		AudioExcludedSection section; // the render gives tapes back to the same arena
		owner.core->delay().discard_buffers();
		noteStructuralEdit(StructuralContainer::DELAY_TAPE);
	}
	endStutter(nullptr);
}

} // namespace deluge::model
