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
/// @brief deluge.dsp.fixed.filter: the filters: the ladders, the SVFs, one-poles, the leaky integrator, the shelf pair,
/// fade-in, and the filter set.
export module deluge.dsp.fixed.filter;

export import :chamberlin_svf;
export import :fade_in;
export import :filter_modes;
export import :filter_set;
export import :high_pass_ladder;
export import :leaky_integrator;
export import :low_pass_ladder;
export import :one_pole;
export import :shelf_pair;
export import :shift_tracker;
export import :svf;
