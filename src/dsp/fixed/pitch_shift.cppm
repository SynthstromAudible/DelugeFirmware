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
/// @brief deluge.dsp.fixed.pitch_shift: the live pitch shifter: its hops, scheduler, play heads, percussive search and
/// input history.
export module deluge.dsp.fixed.pitch_shift;

export import :hop_planner;
export import :hop_scheduler;
export import :input_channel;
export import :input_history;
export import :limits;
export import :live_input;
export import :live_shifter;
export import :percussive_search;
export import :pitch_shift_tuning;
export import :play_head;
export import :waveform_aligner;
