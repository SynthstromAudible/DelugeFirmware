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

#include "modulation/patch/patcher.h"
#include "definitions_cxx.hpp"
#include "modulation/params/param_manager.h"
#include "modulation/params/param_set.h"
#include "modulation/patch/patch_cable.h"
#include "modulation/patch/patch_cable_set.h"
#include "modulation/patch/unipolar_cable.h"
#include "processing/sound/sound.h"
#include <argon.hpp>
#include <array>
#include <limits>
#include <utility>

namespace params = deluge::modulation::params;
namespace unipolar = deluge::modulation::unipolar;

template <bool kLocks>
[[gnu::always_inline]] inline int32_t Patcher::presetValue(uint32_t param, Sound& sound,
                                                           const ParamRenderValues& values) const {
	if constexpr (kLocks) {
		if (std::optional<int32_t> locked = locks_->get(param)) {
			return *locked;
		}
	}
	return sound.getSmoothedPatchedParamValue(static_cast<int32_t>(param), values);
}

namespace {
/// The depth of each cable another one controls, worked out just before the params that use it. Shared by every
/// patcher, so a range Destination is always patched along with the param it leads to. The first is the neutral depth
/// (kNeutralRangeSlot) and never written.
std::array<int32_t, kMaxNumPatchCables + 1> range_values = {unipolar::kOne};

[[gnu::always_inline]] inline int32_t sourceForCable(CableRoute route, const int32_t* source_values) {
	int32_t value = source_values[std::to_underlying(route.source)];
	if (route.form == SourceForm::AS_STORED) {
		return value;
	}
	if (route.form == SourceForm::BIPOLAR_TO_UNIPOLAR) {
		return (value / 2) + (std::numeric_limits<int32_t>::max() / 2);
	}
	if (route.form == SourceForm::AFTERTOUCH_TO_BIPOLAR) {
		return (value - (std::numeric_limits<int32_t>::max() / 2)) * 2;
	}
	// Normally, unlike other sources, aftertouch goes from 0 to 2147483647. This is because we want it to have no
	// effect at its negative extreme, which isn't normally what we want. However, when patched to range, we do want
	// this again, so "transpose" it here.
	return (value - 1073741824) << 1;
}

[[gnu::always_inline]] inline int32_t applyRange(int32_t value, CableRoute route) {
	int32_t small = multiply_32x32_rshift32(value, range_values[route.rangeSlot]);
	return signed_saturate<32 - 5>(small) << 3; // Not sure if these limits are as wide as they could be...
}

/// applyRange() for a cable nothing controls the depth of
[[gnu::always_inline]] inline int32_t applyNeutralRange(int32_t value) {
	static_assert(unipolar::kOne == 1 << 29);
	return signed_saturate<32 - 5>(value >> 3) << 3;
}

/// @param scaled_source the change the cable makes: 536870912 counts as "1"
[[gnu::always_inline]] inline int32_t multiplyIn(int32_t running_total, int32_t scaled_source) {
	return lshiftAndSaturate<3>(multiply_32x32_rshift32(running_total, scaled_source + unipolar::kOne));
}

/// Works out the depth of a cable from the cables controlling it
[[gnu::always_inline]] inline int32_t combineCablesForRange(Destination const& destination, PatchCableSet const& cables,
                                                            const int32_t* source_values) {
	int32_t running_total = unipolar::kOne;
	for (int32_t c = destination.firstCable; c < destination.endCable; c++) {
		int32_t source_value = sourceForCable(cables.resolvedRoute(c), source_values);
		running_total = multiplyIn(running_total, multiply_32x32_rshift32(source_value, cables.resolvedStrength(c)));
	}
	return running_total - unipolar::kOne;
}

/// The bits of a per-cable mask which belong to the Destination's cables
[[gnu::always_inline]] inline uint32_t cablesIn(uint32_t mask, Destination const& destination) {
	return (mask >> destination.firstCable) << (32 - (destination.endCable - destination.firstCable));
}

/// Whether a Destination has only the common kind of cable: not unipolar, and nothing controlling its depth
[[gnu::always_inline]] inline bool hasOnlyPlainCables(Destination const& destination, PatchCableSet const& cables) {
	return cablesIn(cables.resolvedAdditiveUnipolar() | cables.resolvedDepthControlled(), destination) == 0;
}

/// Linear param - combine all cables by multiplying their values (values centred around 1). Inputs effectively range
/// from "0" to "2". Output (product) clips off at "4". For params before the first hybrid one - "Pan" sits at the end
/// of the linear params and is the exception to the rule - it doesn't want this multiplying treatment.
/// @param knob the preset value's contribution
/// @return ideally between -536870912 and 536870912, but may get up to 1610612736 if the total was "4" because of
/// multiple patch cables being multiplied together
[[gnu::always_inline]] inline int32_t combineCablesLinear(Destination const& destination, PatchCableSet const& cables,
                                                          const int32_t* source_values, int32_t knob, int32_t param) {
	if (hasOnlyPlainCables(destination, cables)) [[likely]] {
		int32_t running_total = unipolar::linearBase(knob);
		for (int32_t c = destination.firstCable; c < destination.endCable; c++) {
			int32_t source_value = sourceForCable(cables.resolvedRoute(c), source_values);
			int32_t scaled = multiply_32x32_rshift32(source_value, cables.resolvedStrength(c));
			running_total = multiplyIn(running_total, applyNeutralRange(scaled));
		}
		return running_total - unipolar::kOne;
	}

	// Unipolar cables add to the knob a fraction of its whole range
	int32_t unipolar_sum = 0;
	const uint32_t unipolar_cables = cables.resolvedAdditiveUnipolar();
	const bool any_unipolar = cablesIn(unipolar_cables, destination) != 0;
	if (any_unipolar) {
		for (int32_t c = destination.firstCable; c < destination.endCable; c++) {
			if (((unipolar_cables >> c) & 1) == 0) {
				continue;
			}
			CableRoute route = cables.resolvedRoute(c);
			unipolar_sum = add_saturate(
			    unipolar_sum, unipolar::offset(sourceForCable(route, source_values), cables.resolvedStrength(c),
			                                   range_values[route.rangeSlot], paramRanges[param]));
		}
	}
	int32_t running_total = unipolar::linearBase(knob, unipolar_sum);

	// Then each bipolar cable multiplies in
	for (int32_t c = destination.firstCable; c < destination.endCable; c++) {
		if (any_unipolar && ((unipolar_cables >> c) & 1) != 0) {
			continue;
		}
		CableRoute route = cables.resolvedRoute(c);
		int32_t scaled = multiply_32x32_rshift32(sourceForCable(route, source_values), cables.resolvedStrength(c));
		running_total = multiplyIn(running_total, applyRange(scaled, route));
	}
	return running_total - unipolar::kOne;
}

/// Exp param - combine all cables by adding their values (centred around 0). For params from the first hybrid one on.
/// Totals saturate rather than wrap: wrapping would flip a param at one extreme of its range straight to the other
/// (e.g. cutoff fully closed to fully open) mid-note.
[[gnu::always_inline]] inline int32_t combineCablesExp(Destination const& destination, PatchCableSet const& cables,
                                                       const int32_t* source_values, int32_t knob, int32_t param) {
	int32_t running_total = 0;
	int32_t unipolar_sum = 0;
	const uint32_t unipolar_cables = cables.resolvedAdditiveUnipolar();
	const bool plain = hasOnlyPlainCables(destination, cables);
	const bool squared = hasSquaredCableStrength(param);
	for (int32_t c = destination.firstCable; c < destination.endCable; c++) {
		CableRoute route = cables.resolvedRoute(c);
		int32_t source_value = sourceForCable(route, source_values);
		int32_t strength = cables.resolvedStrength(c);
		if (squared) {
			strength = squaredCableStrength(strength, param, route.source);
		}
		if (plain) [[likely]] {
			running_total =
			    add_saturate(running_total, applyNeutralRange(multiply_32x32_rshift32(source_value, strength)));
			continue;
		}
		// Unipolar cables add a fraction of the knob's whole range; bipolar ones add at a fixed scale
		if (((unipolar_cables >> c) & 1) != 0) {
			unipolar_sum =
			    add_saturate(unipolar_sum, unipolar::offset(source_value, strength, range_values[route.rangeSlot],
			                                                paramRanges[param]));
		}
		else {
			running_total =
			    add_saturate(running_total, applyRange(multiply_32x32_rshift32(source_value, strength), route));
		}
	}

	// Hack for wave index params - make the patching (but not the preset value) stretch twice as far, to allow the
	// opposite end to be reached even if the user's preset value is all the way to one end. These params are
	// "hybrid" ones, and probably in a perfect world I would have made the other ones behave the same way. But I
	// can't break users' songs. Unipolar cables already reach the whole range, so they skip it.
	if (param == params::LOCAL_OSC_A_WAVE_INDEX || param == params::LOCAL_OSC_B_WAVE_INDEX) {
		running_total = lshiftAndSaturate<1>(running_total);
	}
	return add_saturate(add_saturate(running_total, unipolar_sum), knob);
}

/// Work out the depths of the cables that others control, for the sources that changed.
/// @return the first Destination that's a param
[[gnu::always_inline]] inline Destination const* patchRanges(Destination const* destination,
                                                             PatchCableSet const& cables, const int32_t* source_values,
                                                             uint32_t sources_changed) {
	for (int32_t slot = kNeutralRangeSlot + 1; destination->destinationParamDescriptor.data < 0xFFFFFF00;
	     destination++, slot++) {
		if ((destination->sources & sources_changed) != 0) {
			range_values[slot] = getFinalParameterValueLinear(
			    unipolar::kOne, combineCablesForRange(*destination, cables, source_values));
		}
	}
	return destination;
}
} // namespace

/// Turn a param's combined cables into its final value
[[gnu::always_inline]] inline int32_t Patcher::finalValue(const Config& config, int32_t param, int32_t combination) {
	const int32_t neutral = paramNeutralValues[param];
	if (param < config.firstHybridParam) {
		return (param < config.firstNonVolumeParam) ? getFinalParameterValueVolume(neutral, combination)
		                                            : getFinalParameterValueLinear(neutral, combination);
	}
	return (param < config.firstExpParam) ? getFinalParameterValueHybrid(neutral, combination)
	                                      : getFinalParameterValueExpWithDumbEnvelopeHack(neutral, combination, param);
}

/// Patch every param Destination, from the first given, with a source that changed
template <bool kLocks>
[[gnu::always_inline]] inline void Patcher::patchParams(Destination const* destination, uint32_t sources_changed,
                                                        Sound& sound, PatchCableSet const& cables,
                                                        const ParamRenderValues& values, SharedPatching* shared) {
	constexpr uint32_t kLocalSources = ~((uint32_t{1} << std::to_underlying(kFirstLocalSource)) - 1);
	const int32_t* source_values = source_values_.data();
	const Config config = this->config; // A copy, which storing the values can't change
	int32_t* final_values = param_final_values_.data();
	for (; destination->sources != 0; destination++) {
		if ((destination->sources & sources_changed) == 0) {
			continue;
		}
		const int32_t param = destination->destinationParamDescriptor.getJustTheParam();
		// (A Destination's sources include those controlling the depths of its cables)
		const bool sharing = shared != nullptr && (destination->sources & kLocalSources) == 0;
		if (sharing && shared->has(param)) {
			final_values[param - config.firstParam] = shared->get(param);
			continue;
		}
		const int32_t knob = multiply_32x32_rshift32(presetValue<kLocks>(param, sound, values), paramRanges[param]);
		const int32_t combination = (param < config.firstHybridParam)
		                                ? combineCablesLinear(*destination, cables, source_values, knob, param)
		                                : combineCablesExp(*destination, cables, source_values, knob, param);
		const int32_t value = finalValue(config, param, combination);
		final_values[param - config.firstParam] = value;
		if (sharing) {
			shared->set(param, value);
		}
	}
}

/// The value of a param with no cables
[[gnu::always_inline]] inline int32_t Patcher::unpatchedFinalValue(const Config& config, int32_t param,
                                                                   int32_t preset) {
	const int32_t knob = multiply_32x32_rshift32(preset, paramRanges[param]);
	return finalValue(config, param,
	                  (param < config.firstHybridParam) ? unipolar::linearBase(knob) - unipolar::kOne : knob);
}

template <bool kLocks>
void Patcher::recalculateFinalValueForParamWithNoCablesImpl(int32_t p, Sound& sound,
                                                            ParamManagerForTimeline& param_manager) {
	param_final_values_[p - config.firstParam] =
	    unpatchedFinalValue(config, p, presetValue<kLocks>(p, sound, param_manager.patchedRenderValues()));
}

// You may as well check sourcesChanged before calling this.
template <bool kLocks>
void Patcher::performPatchingImpl(uint32_t sources_changed, Sound& sound, ParamManager& param_manager,
                                  SharedPatching* shared) {
	PatchCableSet const& cables = *param_manager.getPatchCableSet();
	Destination const* destination = cables.destinations[config.globality];
	if (destination == nullptr) {
		return;
	}
	sources_changed &= cables.sourcesPatchedToAnything[config.globality];
	if (sources_changed == 0) {
		return;
	}

	cables.resolveForRender();
	destination = patchRanges(destination, cables, source_values_.data(), sources_changed);
	patchParams<kLocks>(destination, sources_changed, sound, cables, param_manager.patchedRenderValues(), shared);
}

namespace {
/// Give a voice the values its sound kept, if every preset value is still the one they're for, as it nearly always is.
/// That's only looked at once all have been compared, as getting an answer out of NEON is slow.
/// @return false if not, and then the values given are to be written over
[[gnu::always_inline]] inline bool copyIfUnchanged(UnpatchedValues const& unpatched, const ParamRenderValues& values,
                                                   int32_t* final_values) {
	if (!unpatched.filled) {
		return false;
	}
	constexpr size_t kLanes = Argon<int32_t>::lanes;
	const std::span<const int32_t> presets = values.first(UnpatchedValues::kNumParams);
	Argon<int32_t> differences{0};
	int32_t difference = 0;
	size_t p = 0;
	for (; p + kLanes <= presets.size(); p += kLanes) {
		differences = differences | (Argon<int32_t>::Load(&presets[p]) ^ Argon<int32_t>::Load(&unpatched.presets[p]));
		Argon<int32_t>::Load(&unpatched.values[p]).StoreTo(&final_values[p]);
	}
	for (; p < presets.size(); p++) {
		difference |= presets[p] ^ unpatched.presets[p];
		final_values[p] = unpatched.values[p];
	}
	return difference == 0 && differences.As<uint32_t>().ReduceMax() == 0;
}
} // namespace

// NOTE: parameter preset values can't be bigger than 536870912, otherwise overflowing will occur

void Patcher::performInitialPatching(Sound& sound, ParamManager& param_manager, UnpatchedValues* unpatched) {
	const ParamRenderValues values = param_manager.patchedRenderValues();
	const Config config = this->config; // A copy, which storing the values can't change
	int32_t* final_values = param_final_values_.data();
	if (unpatched != nullptr && config.globality != GLOBALITY_LOCAL) [[unlikely]] {
		unpatched = nullptr; // Only has room for a voice's params
	}

	// Every param as if it had no patching or locks, and was at its preset value
	if (unpatched == nullptr || !copyIfUnchanged(*unpatched, values, final_values)) {
		for (int32_t p = config.firstParam; p < config.endParams; p++) {
			const int32_t preset = values.get(p);
			if (unpatched != nullptr && unpatched->filled && unpatched->presets[p] == preset) {
				final_values[p - config.firstParam] = unpatched->values[p];
				continue;
			}
			const int32_t value = unpatchedFinalValue(config, p, preset);
			final_values[p - config.firstParam] = value;
			if (unpatched != nullptr) {
				unpatched->presets[p] = preset;
				unpatched->values[p] = value;
			}
		}
		if (unpatched != nullptr) {
			unpatched->filled = true;
		}
	}

	// Then the few which differ overwrite those values. First the one gliding to its preset value through the param
	// LPF, as a lock takes its place
	const int32_t gliding = sound.paramLPF.p;
	if (gliding >= config.firstParam && gliding < config.endParams) [[unlikely]] {
		final_values[gliding - config.firstParam] = unpatchedFinalValue(config, gliding, sound.paramLPF.currentValue);
	}
	if (hasLocks()) [[unlikely]] {
		for (int32_t i = 0; i < locks_->size(); i++) {
			const int32_t p = locks_->params()[i];
			final_values[p - config.firstParam] = unpatchedFinalValue(config, p, locks_->values()[i]);
		}
	}
	constexpr uint32_t kAllSources = 0xFFFFFFFF;
	performPatching(kAllSources, sound, param_manager);
}

// The entry points in patcher.h call these from other files
template void Patcher::performPatchingImpl<false>(uint32_t, Sound&, ParamManager&, SharedPatching*);
template void Patcher::performPatchingImpl<true>(uint32_t, Sound&, ParamManager&, SharedPatching*);
template void Patcher::recalculateFinalValueForParamWithNoCablesImpl<false>(int32_t, Sound&, ParamManagerForTimeline&);
template void Patcher::recalculateFinalValueForParamWithNoCablesImpl<true>(int32_t, Sound&, ParamManagerForTimeline&);
