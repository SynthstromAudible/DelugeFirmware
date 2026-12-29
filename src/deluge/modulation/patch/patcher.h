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

#pragma once

#include "definitions_cxx.hpp"
#include "model/note/note_locks.h"
#include "modulation/params/param.h"
#include <array>
#include <cstdint>
#include <span>

struct CableGroup;

class Sound;
class ParamManagerForTimeline;
class PatchCableSet;
struct Destination;
class ParamManager;
class ParamRenderValues;

enum Globality {
	GLOBALITY_LOCAL = 0,
	GLOBALITY_GLOBAL = 1,
};

/// Values of params which only global sources are patched to, which come out the same for each voice of a sound that's
/// rendered with the same sources changed: the first voice works them out, and the rest take them from here. Lasts for
/// one render of a sound's voices.
class SharedPatching {
public:
	[[nodiscard]] bool has(int32_t param) const { return ((known_ >> param) & 1) != 0; }
	[[nodiscard]] int32_t get(int32_t param) const { return values_[param]; }
	void set(int32_t param, int32_t value) {
		values_[param] = value;
		known_ |= uint64_t{1} << param;
	}

private:
	static constexpr size_t kNumLocalParams = deluge::modulation::params::FIRST_GLOBAL;
	static_assert(kNumLocalParams <= 64);
	uint64_t known_ = 0;
	std::array<int32_t, kNumLocalParams> values_; // Only read once known, so not initialized
};

/// What each of a Voice's params comes to with no cables, which only depends on its preset value. Kept by the Sound
/// from one note to the next, along with the preset values they're for, so that starting a voice only works out those
/// which have changed. Comparing the preset values means nothing has to be told when one changes.
struct UnpatchedValues {
	static constexpr size_t kNumParams = deluge::modulation::params::FIRST_GLOBAL;
	std::array<int32_t, kNumParams> presets{};
	std::array<int32_t, kNumParams> values{};
	bool filled = false; // Until then they mean nothing
};

class Patcher {
public:
	struct Config {
		uint8_t firstParam;
		uint8_t firstNonVolumeParam;
		uint8_t firstHybridParam;
		uint8_t firstExpParam;
		uint8_t endParams;
		uint8_t globality;
	};

	/// `locks`: a Voice's patcher passes its note's parameter locks, which replace the preset (knob / automation) value
	/// of each locked param before cables are applied. nullptr for a Sound's (global) patcher.
	Patcher(const Config& config, std::span<int32_t> source_values, std::span<int32_t> param_final_values,
	        const deluge::note_locks::LockSet* locks = nullptr)
	    : config(config), source_values_(source_values), param_final_values_(param_final_values), locks_(locks) {};
	/// Work out every param, for a voice that's starting or when any may have changed.
	/// `unpatched`: for a Voice, the ones its sound keeps, or nullptr to work everything out.
	void performInitialPatching(Sound& sound, ParamManager& param_manager, UnpatchedValues* unpatched = nullptr);
	// The entry points below check for locks inline, so a voice without them goes straight to the <false>
	// instantiation (the code as it was before locks): these run per voice per render.
	/// `shared`: for a Voice, what the sound's voices rendered before it worked out, or nullptr to share nothing. Every
	/// voice given the same one has to have the same global source values and global sources changed. A voice with
	/// locks doesn't take part, as its preset values are its own.
	void performPatching(uint32_t sources_changed, Sound& sound, ParamManager& param_manager,
	                     SharedPatching* shared = nullptr) {
		hasLocks() ? performPatchingImpl<true>(sources_changed, sound, param_manager, nullptr)
		           : performPatchingImpl<false>(sources_changed, sound, param_manager, shared);
	}
	void recalculateFinalValueForParamWithNoCables(int32_t param, Sound& sound,
	                                               ParamManagerForTimeline& param_manager) {
		hasLocks() ? recalculateFinalValueForParamWithNoCablesImpl<true>(param, sound, param_manager)
		           : recalculateFinalValueForParamWithNoCablesImpl<false>(param, sound, param_manager);
	}

private:
	[[nodiscard]] bool hasLocks() const { return locks_ != nullptr && !locks_->empty(); }
	template <bool kLocks>
	void performPatchingImpl(uint32_t sources_changed, Sound& sound, ParamManager& param_manager,
	                         SharedPatching* shared);
	template <bool kLocks>
	void recalculateFinalValueForParamWithNoCablesImpl(int32_t param, Sound& sound,
	                                                   ParamManagerForTimeline& param_manager);
	template <bool kLocks>
	int32_t presetValue(uint32_t param, Sound& sound, const ParamRenderValues& values) const;

	static int32_t unpatchedFinalValue(const Config& config, int32_t param, int32_t preset);
	template <bool kLocks>
	void patchParams(Destination const* destination, uint32_t sources_changed, Sound& sound,
	                 PatchCableSet const& cables, const ParamRenderValues& values, SharedPatching* shared);
	static int32_t finalValue(const Config& config, int32_t param, int32_t combination);

	const Config& config;
	std::span<int32_t> source_values_;
	std::span<int32_t> param_final_values_;
	const deluge::note_locks::LockSet* locks_;
};
