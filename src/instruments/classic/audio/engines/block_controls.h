/*
 * Copyright © 2014-2023 Synthstrom Audible Limited, 2026 Synthstrom Audible Limited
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

#include "instruments/classic/audio/sources/source_blocks.h" // deluge::synth::BlockControls
import std.compat;
import deluge.dsp.core;

/// @file Bundles a source's already-modulated per-block values into a @ref deluge::synth::BlockControls, for the
/// voice's per-source render (in a @ref deluge::synth::SourceBlock) and for @ref RingModEngine.
namespace deluge::synth {

/// @brief A source's pulse width from its phase-width param: the Q31 param doubled, held to 31 bits first. A signed
/// width, carried as a word: its magnitude is the fraction of the cycle the pulse is high for.
[[nodiscard]] inline uint32_t pulse_width_from(int32_t phase_width) {
	return static_cast<uint32_t>(scale_shl_wrap<1>(clamp_bits<31>(dsp::Q<31>::from_raw(phase_width))).raw());
}

/// Build the already-modulated per-block controls a source component renders from; the component derives its pulse,
/// sync, retrigger, band and scale from them.
synth::BlockControls make_block_controls(dsp::Q<31> amplitude, dsp::Q<31> amplitude_increment, uint32_t pulse_width,
                                         bool apply_amplitude, bool do_osc_sync, dsp::UQ<32> resetter_phase,
                                         dsp::UQ<32> resetter_phase_increment, uint32_t retrigger_phase,
                                         int32_t cpu_direness);

} // namespace deluge::synth
