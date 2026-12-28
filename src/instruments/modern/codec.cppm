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
/// @brief deluge.instruments.modern.codec: the modern instrument's state as a value, its save and load: the layers,
/// each one's row and sound (each row's by its RowCodec), ranges, polyphony, tables, cables, LFOs, envelopes and slots,
/// and the voice priority.
export module deluge.instruments.modern.codec;

export import :tone;
export import :rows;
export import :matrix;
export import :state;
