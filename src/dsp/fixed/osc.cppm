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
/// @brief deluge.dsp.fixed.osc: the oscillators: table, band-limited table, pulse, sine, supersaw, crude shapes, the
/// square cluster, the click, and hard sync (the synced phasor, the sync windower, the synced oscillator).
export module deluge.dsp.fixed.osc;

export import :band_limited_table_oscillator;
export import :click;
export import :crude_oscillators;
export import :pulse_oscillator;
export import :resetter;
export import :sine;
export import :sine_table;
export import :square_cluster;
export import :supersaw;
export import :supersaw_tuning;
export import :sync_windower;
export import :synced_oscillator;
export import :synced_phasor;
export import :table_oscillator;
