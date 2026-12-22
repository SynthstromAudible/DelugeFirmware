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
/// @brief deluge.dsp.fixed.shaping: the shapers: clipping, tanh and its tables, antialiased tanh, the wavefolder, the
/// analog drum's overdrive, bit depth and sample-rate reduction.
export module deluge.dsp.fixed.shaping;

export import :analog_drum_overdrive;
export import :antialiased_tanh;
export import :bit_depth;
export import :clip;
export import :sample_rate_reducer;
export import :tanh;
export import :tanh_kernel;
export import :tanh_small_table;
export import :tanh_table;
export import :wavefolder;
