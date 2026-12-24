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
/// @brief deluge.dsp.fp.physical: the physical models: the bore, bowed and FIR strings, exciters, the FDN, the feedback
/// comb, modal banks, resonators and voices, mode tables, the saturating loop, the string and its voicing.
export module deluge.dsp.fp.physical;

export import :bore;
export import :bowed_string;
export import :exciters;
export import :fdn;
export import :feedback_comb;
export import :fir_string;
export import :modal_bank;
export import :modal_resonator;
export import :modal_voice;
export import :mode_tables;
export import :saturating_loop;
export import :string;
export import :voicing;
