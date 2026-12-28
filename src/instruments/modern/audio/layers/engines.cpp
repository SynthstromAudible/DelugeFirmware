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
/// @brief The instrument's engines' layer run and generation, instantiated once: here, in the render tier's ARM unit
/// with the library flags, so their render is ARM wherever the instrument is built.
module deluge.instruments.modern.audio.layers;

import deluge.instruments.modern.audio.rows;

namespace deluge::instruments::modern::audio::layers {

template struct LayerRun<rows::WarpRow, rows::WfmRow, rows::ResonatorRow>;
template struct Generation<rows::WarpRow, rows::WfmRow, rows::ResonatorRow>;

} // namespace deluge::instruments::modern::audio::layers
