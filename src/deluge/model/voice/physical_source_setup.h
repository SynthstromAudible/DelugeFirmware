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
#include "dsp/fixed/osc/physical/part.h"
#include "model/voice/paired_source_controls.h"
#include "model/voice/paired_source_setup.h"
#include "model/voice/physical_exciter_mapping.h"
#include <argon.hpp>
#include <array>
#include <cstdint>

/// @file
/// @brief A physical sound's settings and params as the physical engine takes them (voice_physical.cpp): which exciter
/// and resonator each source plays, the routing, and each source's setup for a block. Apart from the voice so that it
/// can be checked on its own (tests/spec/physical_glue_spec.cpp).
namespace physical_source_setup {
using deluge::dsp::fixed::analog::BlockParams;
using deluge::dsp::fixed::physical::Exciter;
using deluge::dsp::fixed::physical::Resonator;
using deluge::dsp::fixed::physical::Routing;
using deluge::dsp::fixed::physical::SourceSetup;
using deluge::dsp::fixed::physical::SourceState;
using paired_source_setup::PairedSourceEndpoints;

/// The resonator a warp type plays as: the virtual analog mode's are off here
constexpr Resonator resonatorFor(AnalogWarpType type) {
	switch (type) {
	case AnalogWarpType::STRING:
		return Resonator::STRING;
	case AnalogWarpType::BAR:
		return Resonator::BAR;
	case AnalogWarpType::BELL:
		return Resonator::BELL;
	case AnalogWarpType::DRUM:
		return Resonator::DRUM;
	case AnalogWarpType::OFF:
	case AnalogWarpType::FM:
	case AnalogWarpType::SYNC:
	case AnalogWarpType::RING:
	case AnalogWarpType::PHASE_DISTORTION:
		break;
	}
	return Resonator::OFF;
}

/// A sound's routing as the engine takes it: the same values
constexpr Routing routingFor(PhysicalRouting routing) {
	return static_cast<Routing>(routing);
}

static_assert(util::to_underlying(PhysicalRouting::PAIRS) == util::to_underlying(Routing::PAIRS)
                  && util::to_underlying(PhysicalRouting::CHAIN) == util::to_underlying(Routing::CHAIN)
                  && util::to_underlying(PhysicalRouting::PARALLEL) == util::to_underlying(Routing::PARALLEL),
              "a sound's routing is passed to the engine as it is");

/// What every voice of a physical sound shares for a block: each source's exciter, from its osc's type in
/// @p oscTypes, and its resonator, from its modulator's warp type in @p warpTypes, with the resonator's pitch as a
/// ratio of the note's in @p ratioHundredths (warpRatioHundredths())
inline PairedSourceBlock blockFor(const std::array<OscType, kNumSources>& oscTypes,
                                  const std::array<AnalogWarpType, kNumModulators>& warpTypes,
                                  const std::array<int32_t, kNumModulators>& ratioHundredths) {
	using paired_source_setup::kShapeScale;
	PairedSourceBlock block{
	    .models = {util::to_underlying(deluge::model::voice::physicalExciterFor(oscTypes[0])),
	               util::to_underlying(deluge::model::voice::physicalExciterFor(oscTypes[1]))},
	    .warpTypes = {},
	    .bandLimitAbove = 0,
	    // Each resonator's shape (stiffness or structure) and each exciter's (its position), 0 to 1
	    .shapeScales = {kShapeScale, kShapeScale, kShapeScale, kShapeScale},
	    .warperScales = {},
	};
	for (int32_t m = 0; m < kNumModulators; m++) {
		const uint8_t resonator = util::to_underlying(resonatorFor(warpTypes[m]));
		block.warpTypes[0][m] = resonator;
		block.warpTypes[1][m] = resonator;
		// A resonator's output level, 1 at its menu's 50 (a square law, as a level's is)
		block.warperScales[kNumModulators + m] = 1.f / paired_source_setup::kFullLevel;
		block.warperScales[m] = static_cast<float>(ratioHundredths[m]) * 0.01f * 0x1p-24f;
	}
	return block;
}

/// A resonator's damping from its modulator's pulse width, @p pulseWidth, −1 to 1 (a hybrid param's final value goes
/// no further): ((PW + 1) / 2)², 0 to 1 across its menu as a level's square law, 0 at its bottom
[[gnu::always_inline]] inline float dampingFor(float pulseWidth) {
	const float fromBottom = (pulseWidth + 1.f) * 0.5f;
	return fromBottom * fromBottom;
}

/// A resonator's output level from its modulator's level as blockFor() scales it (its warper's colour): 1 at its
/// menu's 50, and never below 0
[[gnu::always_inline]] inline float levelFor(float colour) {
	return Argon<float>{colour}.Max(Argon<float>{0.f}).GetLane<0>();
}

/// Set @p setup to source @p s's for a block from @p block, its params, @p endpoints (sourceEndpoints()), and its
/// exciter's gain, @p gain: what every part of a voice shares. A part's own are left for placeSource(): its exciter
/// off, and no increment, state or line
[[gnu::always_inline]] inline void setUpSource(SourceSetup& setup, const PairedSourceBlock& block,
                                               const PairedSourceEndpoints& endpoints, const BlockParams::Ramp& gain,
                                               int32_t s) {
	const paired_source_setup::PairedSourceParams& exciter = endpoints.oscillators[s];
	const paired_source_setup::PairedSourceParams& resonator = endpoints.warpers[s];
	setup = {
	    .exciter = static_cast<Exciter>(block.models[s]),
	    .exciter_on = false,
	    .resonator = static_cast<Resonator>(block.warpTypes[0][s]),
	    .increment = 0,
	    .exciter_params = {exciter.timbre, exciter.colour, exciter.shape},
	    .ratio = endpoints.ratios[s],
	    .resonator_params = {resonator.timbre, dampingFor(resonator.timbre), resonator.shape},
	    .level = levelFor(resonator.colour),
	    .gain = gain,
	    .state = nullptr,
	    .line = nullptr,
	};
}

/// A part's own of @p setup: its exciter part of the note while its source is @p active (a source the routing keeps
/// for its resonator alone isn't), at @p increment, with @p state and @p line. A null @p state leaves it out
[[gnu::always_inline]] inline void placeSource(SourceSetup& setup, bool active, uint32_t increment, SourceState* state,
                                               float* line) {
	setup.exciter_on = active;
	setup.increment = increment;
	setup.state = state;
	setup.line = line;
}

} // namespace physical_source_setup
