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
/// @brief deluge.instruments.classic.audio.sources: The instrument's sources: the oscillators (virtual analog,
/// supersaw, wavetable), the DX7, the source table and the slot a voice renders each source through.
export module deluge.instruments.classic.audio.sources;

export import :dx7;
export import :input;
export import :oscillator;
export import :sample;
export import :slot;
export import :supersaw;
export import :table;
export import :va_shapes;
export import :virtual_analog;
export import :wavetable;
