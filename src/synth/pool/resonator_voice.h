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

#include "synth/pool/filter_amp_stage.h"
#include "synth/pool/resonator_stage.h"
#include "synth/pool/shaper_stage.h"
#include "synth/pool/tone.h"

#include <tuple>

/// @file
/// @brief The resonator engine's voice: an exciter into a resonator (fp::ResonatorStage), then the tone stages.
namespace deluge::synth::fp {

/// @brief A resonator sound's choices: the kinds a part takes at its start, and the tone.
struct ResonatorSound {
	ExciterKind exciter = ExciterKind::BURST;
	ResonatorKind resonator = ResonatorKind::FIR_STRING;
	ToneSound tone{}; ///< The shaper slot's kind and the filter/amp's path.
	bool operator==(const ResonatorSound&) const = default;
};

/// @brief The resonator voice: its source, then the shaper and the filter/amp, as the other float engines'.
using ResonatorToneChain = std::tuple<ResonatorStage, ShaperStage, FilterAmpStage>;

/// @brief The resonator source's bank costs on the A9, cycles a sample a bank, before the tone stages: the FIR string
/// gliding (any pitch movement glides) with its exciter, a part at a time, from the resonator spikes' bench until the
/// engine's own (docs/dev/a9_dsp_performance.md).
inline constexpr CostTable kResonatorCosts{.mono = 60.f, .poly2 = 120.f, .poly4 = 240.f};

} // namespace deluge::synth::fp
