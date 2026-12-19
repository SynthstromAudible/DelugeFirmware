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
#include "serialization/schema/extras.h"
import std.compat;

namespace deluge::model {

/// @brief The effect settings a new owner takes from the song being loaded, or else the current one (with neither, the
/// stored default tick magnitude).
[[nodiscard]] deluge::effects::SongDefaults songDefaults();

/// @brief The effect settings a new owner takes in a song of @p tick_magnitude (its input tick magnitude): the delay
/// and the sidechain synced to the song.
/// @param tick_magnitude The song's input tick magnitude.
/// @return The defaults.
[[nodiscard]] deluge::effects::SongDefaults songDefaults(int32_t tick_magnitude);

/// @brief An effects owner's settings and the render's copy of them. The settings live in a record (a sound's
/// SoundState, a host chain's FxChain) while one is bound, else here. A bound binding holds no pointer into the record:
/// it finds the settings through its source at each read, so a write that copies the record (a version an undo step
/// holds) or an undo that puts another version in place is read as it stands. The render reads only the copy, which
/// project() replaces with the render excluded, together with the ring, grain and delay memory the settings need.
class EffectsBinding {
public:
	/// @brief Default settings: the delay synced at the pre-loaded (else current) song's tick magnitude, the default
	/// sidechain; the render's copy equal to them.
	EffectsBinding();

	/// @brief Where a bound binding finds its settings: @p read on @p owner, giving the record's settings, or null
	/// where the record is gone (the binding then reads its own).
	struct Source {
		const deluge::effects::EffectStates* (*read)(const void* owner){nullptr};
		const void* owner{nullptr};
	};

	/// @return The settings: the bound record's as its source finds them now, else this binding's own.
	[[nodiscard]] const deluge::effects::EffectStates& effects() const {
		const deluge::effects::EffectStates* record = source_.read != nullptr ? source_.read(source_.owner) : nullptr;
		return record != nullptr ? *record : own_;
	}

	/// @return Whether the binding plays a record's effects (bind()) rather than its own.
	[[nodiscard]] bool bound() const { return source_.read != nullptr; }

	/// @brief Makes @p next the settings. A bound record is written only through its owner's record writer, which binds
	/// again where the write left it: here the binding lets the record go and keeps @p next itself. Does not project.
	/// @param next The new settings.
	void store(const deluge::effects::EffectStates& next);

	/// @brief Plays the settings @p source finds, reading them there at each read and never writing them; an empty
	/// source keeps them here again, copying the record's back. Does not project.
	/// @param source Where the settings are found, or an empty source.
	void bind(Source source);

	/// @return The render's copy of the settings: the render reads nothing else of them.
	[[nodiscard]] const deluge::effects::EffectStates& renderEffects() const { return render_effects_; }

	/// @return The render's copy of a host chain's selected mod FX knob, which its soft off reads; a sound's is not
	/// read.
	[[nodiscard]] ModFXParam renderModFXParam() const { return render_mod_fx_param_; }

	/// @brief Copies the settings into the render's copy with the render excluded, committing the ring, grain and
	/// delay memory @p core needs for them.
	/// @param core         The owner's chain core.
	/// @param delayReserve The delay tape the owner's settings need, in frames (see delayReserveFrames).
	/// @param modFXParam   A host chain's selected mod FX knob, which its soft off reads; nullopt for a sound, whose
	/// copy keeps the value it has.
	void project(deluge::effects::ChainCore& core, std::size_t delayReserve, std::optional<ModFXParam> modFXParam);

	/// Set by a read whose element saves no delay type: the type is worked out once the owner's params are read
	/// (deluge::model::resolvePendingDelayTypes), which clears it.
	bool delay_type_pending{false};

	/// A host chain's keys main writes that next does not read (project/main_keys.h): its effects keys, and its
	/// default params' under "defaultParams" (the song's set under "songParams"). Read with the owner's element and
	/// written back with it; a sound keeps its own on its routing record instead.
	deluge::serialization::schema::Extras main_keys;

private:
	deluge::effects::EffectStates own_{};
	Source source_{};
	deluge::effects::EffectStates render_effects_{};
	ModFXParam render_mod_fx_param_{ModFXParam::Feedback};
};

} // namespace deluge::model
