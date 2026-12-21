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
/// @brief deluge.dsp.drivers: the loops that run a kernel over a block. A kernel writes only its per-sample
/// arithmetic; a driver steps it over a block on the path its step type picks (scalar, SIMD, stereo SIMD), writes every
/// sample including a partial final step, and keeps rendering in place safe. Mono (one stream), Linked and Stereo (N
/// interleaved streams sharing one set of coefficients), Control (block-rate control signals), Chain (a kernel made of
/// kernels, stepped in one pass), and the float lanes' Poly and Bank (N copies of a kernel, one per NEON lane). Built
/// on deluge.dsp.core and deluge.dsp.vector, which it does not re-export.
export module deluge.dsp.drivers;

export import :bank;
export import :chain;
export import :control;
export import :copies;
export import :linked;
export import :mono;
export import :poly;
export import :poly_kernel;
export import :sample_lanes;
export import :stereo;
