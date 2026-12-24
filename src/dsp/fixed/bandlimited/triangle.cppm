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

export module deluge.dsp.fixed.bandlimited:triangle;

import :band_limited_table;

export namespace deluge::dsp::fixed {

/// @brief The band-limited triangle wave kernel: its six anti-aliasing bands (its own pitch
/// ladder, distinct from the standard get_table_number ladder), owning their LUTs.
[[nodiscard]] const BandlimitedTable& triangle_bandlimited_table();

} // namespace deluge::dsp::fixed
