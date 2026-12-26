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
/// @brief deluge.dsp.fixed.timestretch: the sample time stretcher: its hops, crossfades, cache tail and percussive
/// analysis.
export module deluge.dsp.fixed.timestretch;

export import :cache_tail;
export import :context;
export import :crossfade;
export import :hop_clock;
export import :hop_planner;
export import :hop_tuning;
export import :leases;
export import :mix;
export import :perc_analysis;
export import :perc_fill;
export import :position;
export import :ratio;
export import :stretch_port;
export import :stretcher;
export import :waveform_aligner;
