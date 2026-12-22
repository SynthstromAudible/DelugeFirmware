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
/// @brief deluge.dsp.fixed.dx7: the DX7 FM voice: operators, algorithms, envelopes, the LFO, patches and tables.
export module deluge.dsp.fixed.dx7;

export import :algorithms;
export import :envelope;
export import :envelope_params;
export import :graph;
export import :lfo;
export import :lfo_delay;
export import :lookup;
export import :mki_feedback_stack;
export import :modern_vector_operator;
export import :fm_operator;
export import :patch;
export import :pitch_envelope;
export import :tables;
export import :voice;
export import :voice_scaling;
