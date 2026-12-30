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
/// @brief deluge.instruments.modern.audio.pool: the modern instrument's voice pool: its stages, voices and tone, and
/// the pool that runs them a bank of lanes at a time
export module deluge.instruments.modern.audio.pool;

export import :bank_shapes;
export import :blep_voice;
export import :filter_amp_stage;
export import :owned_pool;
export import :resonator_stage;
export import :resonator_voice;
export import :shaper_stage;
export import :stage;
export import :tone;
export import :voice_pool;
export import :warp_voice;
export import :wfm_kernels;
export import :wfm_topology;
export import :wfm_voice;
