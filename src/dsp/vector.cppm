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
/// @brief deluge.dsp.vector: the DSP library's vector machinery over Argon (NEON on the device, SIMDe on a host): the
/// fixed-point vector types and their operations (QVec), stereo vectors, the vector steps, the float lane packs, the
/// u32 phase packs (U32Pack) and the scalar forms of the NEON reciprocal estimates. Built on deluge.dsp.core, which it
/// re-exports.
export module deluge.dsp.vector;

export import deluge.dsp.core;
export import :fixed_point;
export import :stereo;
export import :step;
export import :recip_estimate;
export import :pack_f32;
export import :u32_pack;
