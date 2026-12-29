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
/// @brief deluge.dsp.core: the DSP library's vocabulary (the fixed-point formats in deluge::dsp, the sample and block
/// types, stereo pairs and frames, lane packs, modes, the supersaw's tuning both backends share) and the kernel
/// framework (the kernel concepts, kernel_ops). The drivers that run kernels and the vector machinery are built on it.
/// Rules: core/README.md.
export module deluge.dsp.core;

export import :fixed_point;
export import :stereo_pair;
export import :frame;
export import :channel_select;
export import :pack;
export import :mode;
export import :blocks;
export import :concepts;
export import :kernel;
export import :buffer_view;
export import :lanes;
export import :phasor;
export import :wrapping;
export import :supersaw_tuning;
