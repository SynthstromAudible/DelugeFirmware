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

/// @file
/// @brief The resonator engine's voice: an exciter into a resonator (audio::pool::ResonatorStage), then the tone
/// stages.
export module deluge.instruments.modern.audio.pool:resonator_voice;

import std;
import :bank_shapes;
import :filter_amp_stage;
import :resonator_stage;
import :shaper_stage;
import :tone;

export namespace deluge::instruments::modern::audio::pool {

/// @brief A resonator sound's choices: the kinds a part takes at its start, and the tone.
struct ResonatorSound {
	ExciterKind exciter = ExciterKind::Noise;
	ResonatorKind resonator = ResonatorKind::String;
	ToneSound tone{}; ///< The shaper slot's kind and the filter/amp's path.
	bool operator==(const ResonatorSound&) const = default;
};

/// @brief The resonator voice: its source, then the shaper and the filter/amp, as the other float engines'.
using ResonatorToneChain = std::tuple<ResonatorStage, ShaperStage, FilterAmpStage>;

/// @brief The resonator voice's bank costs on the A9, cycles a sample a bank, with the SVF and amp (as the other
/// voices' costs) and before tone_costs adds its tone chain: the FIR string gliding (any pitch movement glides), struck
/// by a burst, its line in on-chip SRAM: fp_pool_resonator_glide_{1,2,4} times the bank's parts, less kToneChainCosts
/// (docs/dev/a9_dsp_performance.md, "Per-voice lines").
inline constexpr CostTable kResonatorCosts{.mono = 104.44f, .poly2 = 180.46f, .poly4 = 348.08f};
/// @brief The Bowed resonator's bank costs (before the tone stages): the gliding fp_pool_resonator_bowed_glide_N
/// cases times the bank's parts, less kToneChainCosts, as the string's.
inline constexpr CostTable kResonatorBowedCosts{.mono = 131.39f, .poly2 = 234.8f, .poly4 = 458.72f};
/// @brief The Body resonator's bank costs (before the tone stages): the gliding fp_pool_resonator_body_glide_N cases
/// times the bank's parts, less kToneChainCosts, as the string's.
inline constexpr CostTable kResonatorBodyCosts{.mono = 297.65f, .poly2 = 575.52f, .poly4 = 1155.04f};
/// @brief The Modal resonator's bank costs (before the tone stages): the gliding fp_pool_resonator_modal_glide_N
/// cases times the bank's parts, less kToneChainCosts, as the string's.
inline constexpr CostTable kResonatorModalCosts{.mono = 318.59f, .poly2 = 557.76f, .poly4 = 1045.88f};

} // namespace deluge::instruments::modern::audio::pool
