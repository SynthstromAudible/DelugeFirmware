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

import std.compat;

/// @file
/// @brief The engine-view record: what one sound's engine is doing this block, for the screen to draw. Every engine,
///        classic and float, reports through this one record; the render fills it for the watched sound and publishes
///        it up through an `Observation` (docs/dev/target_architecture.md §4.2, mechanism 4). It is never saved.

namespace deluge::plugin {

/// @brief Which engine filled a record, so the screen knows how to read its params and extras.
enum class EngineKind : uint8_t {
	None,           ///< Nothing reported: no watched sound, or it is not sounding.
	Subtractive,    ///< The classic subtractive engine.
	Fm,             ///< The classic FM engine.
	Ringmod,        ///< The classic ring-mod engine.
	Dx7,            ///< The DX7 engine.
	Sample,         ///< A sample oscillator.
	Wavetable,      ///< The classic wavetable oscillator.
	FloatWarp,      ///< The float instrument's warp engine.
	FloatWfm,       ///< The float instrument's Wavetable FM engine.
	FloatResonator, ///< The float instrument's resonator.
};

/// @brief Param slots in a record: the float rows' widest param set. The classic voice-local range must fit
///        (asserted where the classic report fills it).
inline constexpr std::size_t kEngineViewParams = 144;
/// @brief Per-engine extra values in a record.
inline constexpr std::size_t kEngineViewExtra = 24;

/// @brief One sound's engine this block, as its newest voice has it.
struct EngineView {
	EngineKind kind = EngineKind::None;
	bool sounding = false;    ///< Any voice is sounding; when not, `params` and `extra` are the last that did.
	uint8_t layer = 0;        ///< Which of the sound's layers (a float instrument's) filled it.
	uint16_t param_count = 0; ///< How many of `params` are filled.
	uint32_t age_samples = 0; ///< Samples since the newest voice started.
	uint32_t watch = 0;       ///< The serial of the watch list it was made under: a watcher drops another watch's.
	/// `params[id]`: the newest voice's modulated value of param `id` this block. A float engine's are its row's
	/// values in the row's own units; a classic engine's are its matrix's int32 values, as floats.
	std::array<float, kEngineViewParams> params{};
	/// Per kind: Fm and Dx7, `[0..5]` the ops' envelope levels 0..1; FloatResonator, `[0]` seconds since the strike
	/// and `[1..16]` the mode levels; Sample, `[0..7]` the sounding voices' play positions 0..1, newest first, NaN
	/// unused. The rest unused.
	std::array<float, kEngineViewExtra> extra{};
};

} // namespace deluge::plugin
