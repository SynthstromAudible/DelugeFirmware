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
#include "plugin/types/param.h"
#include "util/misc.h"
import std.compat;
import deluge.dsp.core;
import deluge.instruments.classic.patch;
import deluge.note_devices.arp.params;
import deluge.instruments.classic.audio.matrix;

class ParamManager;
class ExpressionParamSet;
namespace deluge::modulation {
class CompiledRouting;
}

namespace deluge::players {

/// @brief What the render reads of a sound's or a track's params: the played values in the engine's layout, the
///        compiled routing, the arp's values. A player gives them; so does a manager (the interaction tier's, and the
///        render's until it plays players).
class ParamReads {
public:
	/// @brief Unpatched param @p p's played value.
	[[nodiscard]] virtual int32_t unpatched(int32_t p) const = 0;
	/// @brief Patched param @p p's played value.
	[[nodiscard]] virtual int32_t patched(int32_t p) const = 0;
	/// @brief Cable @p c's depth, in the routing's cable order.
	[[nodiscard]] virtual int32_t depth(int32_t c) const = 0;
	/// @brief How many cables lead the order as usable.
	[[nodiscard]] virtual uint8_t usable_cables() const = 0;
	/// @brief The arp's values, or nullptr-like defaults when there is no arp (see has_arp()).
	[[nodiscard]] virtual note_devices::arp::params::Values arp_values() const = 0;
	[[nodiscard]] virtual bool has_arp() const = 0;
	/// @brief The matrix program compiled with the routing; nullptr with none.
	[[nodiscard]] virtual const instruments::classic::audio::matrix::Program* program() const = 0;
	/// @brief The routed destination of patched param @p p, or nullptr when no cable reaches it.
	[[nodiscard]] virtual const instruments::classic::audio::matrix::RoutedDestination*
	destination(int32_t p) const = 0;
	/// @brief A bit per source any cable of @p scope reads.
	[[nodiscard]] virtual uint32_t sources_patched(instruments::classic::audio::matrix::Scope scope) const = 0;
	/// @brief Whether patched param @p p holds something other than @p neutral: automated, or away from it.
	[[nodiscard]] virtual bool contains_something(int32_t p, uint32_t neutral) const = 0;
	/// @brief Whether unpatched param @p p is automated.
	[[nodiscard]] virtual bool unpatched_automated(int32_t p) const = 0;
	/// @brief Whether unpatched param @p p holds something other than @p neutral.
	[[nodiscard]] virtual bool unpatched_contains_something(int32_t p, uint32_t neutral) const = 0;
	/// @brief Whether patched param @p p is automated (its lane has nodes).
	[[nodiscard]] virtual bool automated(int32_t p) const = 0;
	/// @brief Where the cable from @p source to @p target is in the routing's order, or 255 with none.
	[[nodiscard]] virtual uint8_t cable_index(PatchSource source,
	                                          instruments::classic::patch::CableTarget target) const = 0;
	/// @brief The expression set (bend ranges), still the manager's (P5-4a2b2), or nullptr.
	[[nodiscard]] virtual const ExpressionParamSet* expression() const = 0;

	// The params are stored words; these read them in their formats
	[[nodiscard]] dsp::Q<31> knob(int32_t p) const { return dsp::Q<31>::from_raw(unpatched(p)); }
	[[nodiscard]] dsp::Q<31> patched_knob(int32_t p) const { return dsp::Q<31>::from_raw(patched(p)); }
	/// @brief Cable @p c's depth, Q30.
	[[nodiscard]] dsp::Q<30> cable_depth(int32_t c) const { return dsp::Q<30>::from_raw(depth(c)); }
	/// @brief Arp param @p id's knob, or zero (the arp's starting rate) with no arp.
	[[nodiscard]] dsp::Q<31> arp_knob(plugin::ParamId id) const {
		return has_arp() ? dsp::Q<31>::from_raw(arp_values()[id]) : dsp::Q<31>{};
	}
	[[nodiscard]] bool modulated(int32_t p) const { return destination(p) != nullptr; }
	[[nodiscard]] bool wired(PatchSource s) const {
		return ((sources_patched(instruments::classic::audio::matrix::Scope::Voice)
		         | sources_patched(instruments::classic::audio::matrix::Scope::Sound))
		        >> util::to_underlying(s))
		       & 1u;
	}
	[[nodiscard]] uint32_t sources_wired(instruments::classic::audio::matrix::Scope scope) const {
		return sources_patched(scope);
	}
	/// @brief Whether a patched param can sound: its value or automation rises above its minimum somewhere.
	[[nodiscard]] bool can_sound(int32_t p) const {
		return contains_something(p, static_cast<uint32_t>(std::numeric_limits<int32_t>::min()));
	}
	[[nodiscard]] std::array<uint8_t, 2> bend_ranges() const;

protected:
	~ParamReads() = default;
};

/// @brief The reads on a manager: its structure (routing, cable order, automation) as the model holds it now, and the
///        values playing (its player's, where one plays its sets: the manager no longer steps them).
class ManagerReads final : public ParamReads {
public:
	explicit ManagerReads(ParamManager& manager) : manager_(&manager) {}
	[[nodiscard]] int32_t unpatched(int32_t p) const override;
	[[nodiscard]] int32_t patched(int32_t p) const override;
	[[nodiscard]] int32_t depth(int32_t c) const override;
	[[nodiscard]] uint8_t usable_cables() const override;
	[[nodiscard]] note_devices::arp::params::Values arp_values() const override;
	[[nodiscard]] bool has_arp() const override;
	[[nodiscard]] const instruments::classic::audio::matrix::Program* program() const override;
	[[nodiscard]] const instruments::classic::audio::matrix::RoutedDestination* destination(int32_t p) const override;
	[[nodiscard]] uint32_t sources_patched(instruments::classic::audio::matrix::Scope scope) const override;
	[[nodiscard]] bool contains_something(int32_t p, uint32_t neutral) const override;
	[[nodiscard]] bool automated(int32_t p) const override;
	[[nodiscard]] bool unpatched_automated(int32_t p) const override;
	[[nodiscard]] bool unpatched_contains_something(int32_t p, uint32_t neutral) const override;
	[[nodiscard]] uint8_t cable_index(PatchSource source,
	                                  instruments::classic::patch::CableTarget target) const override;
	[[nodiscard]] const ExpressionParamSet* expression() const override;
	[[nodiscard]] ParamManager& manager() const { return *manager_; }

private:
	ParamManager* manager_;
};

/// @brief Where the render read a manager rather than a player: each counted on its own (playerManagerReadsBy).
enum class ManagerReadSite : uint8_t {
	SoundFallback,  ///< a sound's reads, no player playing its manager
	TrackFallback,  ///< a track chain's reads, no track player playing its manager
	SongFallback,   ///< the master chain's reads, the song's player not playing its manager
	TickAutomation, ///< a tick asked a manager whether its sets hold automation (a seek's gate is not a tick)
	TickStep,       ///< a tick stepped a manager's sets
	ArpFallback,    ///< an arp took a manager's arp set, no clip player playing it
	Preview,        ///< the sample preview rendered from its manager
	Count,
};
/// @brief A render read fell back to a manager at @p site: counted in alpha builds, on the render tier
///        (playerManagerReads, and playerManagerReadsBy per site).
void noteManagerRead(ManagerReadSite site);
/// @brief Whether the caller is the render: it reads players; the interaction tier keeps reading its managers.
[[nodiscard]] bool onRenderTier();

/// @brief The routed destination of patched param @p p in @p routing (nullptr with none): the linear search the cable
///        set has always made.
[[nodiscard]] const instruments::classic::audio::matrix::RoutedDestination*
destination_in(const modulation::CompiledRouting* routing, int32_t p);

} // namespace deluge::players
