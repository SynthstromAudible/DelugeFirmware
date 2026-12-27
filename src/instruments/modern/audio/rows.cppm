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
/// @brief deluge.instruments.modern.audio.rows: the modern instrument's engine rows, each a whole voice chain for the
/// voice pool: its sound (the choices that pick code), its own params, the per-part numbers it writes each block and
/// what it books. Their save and load is the instrument's codec.
export module deluge.instruments.modern.audio.rows;

export import :contract;
export import :tone_controls;
export import :warp;
export import :wfm;
export import :resonator;
