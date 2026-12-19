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

#pragma once

#include "definitions_cxx.hpp"
#include "effects/chain_core.h"
#include "effects/state.h"
#include "model/fx/chain_view.h"
#include "model/fx/effects_binding.h"
#include "model/fx/knob_carrier.h"
#include "modulation/params/param.h"
#include "project/fx_chain.h"
#include "project/song.h"

class Sound;

namespace deluge::model {

/// @brief One owner's effects: its chain core, the binding that holds its settings and the render's copy, a host
/// chain's view, and the sound when the owner is one. A value: the owner outlives every copy.
struct EffectsOwner {
	effects::ChainCore* core{}; ///< The owner's chain core; never null.
	EffectsBinding* binding{};  ///< The owner's settings and render copy; never null.
	ChainView* view{};          ///< A host chain's view (a kit, an audio track, the master); null for a sound.
	::Sound* sound{};           ///< The sound, for a sound; null for a host chain.
	KnobCarrier* knobs{};       ///< The learned knobs the owner holds outside a song's table; never null.

	/// @return The owner's settings.
	[[nodiscard]] const effects::EffectStates& effects() const { return binding->effects(); }
	/// @return Whose unpatched params the owner's knobs name: UnpatchedSound for a sound, else UnpatchedGlobal.
	[[nodiscard]] modulation::params::Kind unpatchedKind() const {
		return sound != nullptr ? modulation::params::Kind::UnpatchedSound : modulation::params::Kind::UnpatchedGlobal;
	}
};

/// @brief Copies the owner's settings into the render's copy with the render excluded, with the delay reserve the
/// current song gives its delay (none with no song current or the delay OFF) and a host chain's selected mod FX knob.
/// @param owner The owner.
void projectEffects(EffectsOwner owner);

/// @brief Makes @p next the owner's settings, in its bound record while there is one, and projects them.
/// @param owner The owner.
/// @param next  The new settings.
void storeEffects(EffectsOwner owner, const effects::EffectStates& next);

/// @brief Keeps the owner's settings where @p source finds them (an empty source: in the binding again, the record's
/// copied back), and projects them.
/// @param owner  The owner.
/// @param source Where the settings are found.
void bindEffects(EffectsOwner owner, EffectsBinding::Source source);

/// @return Where a host chain bound through @p view finds its settings: the chain record the view names, at each read.
/// @param view The chain's view; it outlives the binding.
[[nodiscard]] EffectsBinding::Source chainSource(const ChainView& view);

/// @brief A bound owner's render copy follows its record as it stands now (a write or an undo put another version in
/// place): it projects where the copy differs; nothing when it is the same, or the owner is not bound.
/// @param owner The owner.
void followRecord(EffectsOwner owner);

/// @brief Sets which mod FX value and filter a host chain's knobs edit, in its bound record while there is one, and
/// projects the settings with it.
/// @pre owner.view != nullptr.
/// @param owner The host chain's owner.
/// @param param Which mod FX value.
/// @param type  Which filter.
void setChainView(EffectsOwner owner, ModFXParam param, FilterType type);

/// @brief The host chain plays the chain @p address names in @p model from now on: the record takes the settings and
/// the view played now. Nothing when it already plays that chain, or the model holds none there.
/// @pre owner.view != nullptr.
/// @param owner   The host chain's owner.
/// @param model   The model holding the chain, which outlives the binding (unbindChain() runs before it goes).
/// @param address The chain's address.
void bindChain(EffectsOwner owner, project::Song& model, project::ChainAddress address);

/// @brief Takes back the settings and the view the bound record holds, before the record goes; nothing when unbound.
/// @pre owner.view != nullptr.
/// @param owner The host chain's owner.
void unbindChain(EffectsOwner owner);

/// @brief Clears the owner's mod FX memory, as a sound cutting its tail does: the grain's grains and first pass, or a
/// comb type's delay line or phaser memories; nothing with no mod FX playing.
/// @param owner The owner.
void clearModFXMemory(EffectsOwner owner);

/// @brief The owner won't render for a while (hibernation, or a drum left with no row): its delay's tapes go back with
/// the render excluded, and the song's stutter ends.
/// @param owner The owner.
void chainWontRender(EffectsOwner owner);

/// @brief Makes the owner's settings its current ones with @p change applied to a copy of them, and projects them: a
/// direct change, for an owner whose settings are its own to set (no Edit, no record hand-over).
/// @param owner  The owner.
/// @param change Applied to the copy, as `change(effects::EffectStates&)`.
template <class Change>
void changeEffects(EffectsOwner owner, Change&& change) {
	effects::EffectStates next = owner.effects();
	change(next);
	storeEffects(owner, next);
}

} // namespace deluge::model
