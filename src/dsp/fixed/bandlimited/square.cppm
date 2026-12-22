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

export module deluge.dsp.fixed.bandlimited:square;

import :band_limited_table;

export namespace deluge::dsp::fixed {

/// @brief The band-limited square wave kernel (also the band for the perfect-pulse ring-mod):
/// its anti-aliased square bands, owning their LUTs and exposing only the band set.
[[nodiscard]] const BandlimitedTable& square_bandlimited_table();

} // namespace deluge::dsp::fixed
