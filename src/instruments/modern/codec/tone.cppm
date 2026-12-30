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

module;

/// @file
/// @brief A modern row sound's tone (its shaper kind and filter/amp path) in its saved state.
export module deluge.instruments.modern.codec:tone;

import deluge.instruments.modern.audio.pool;
import deluge.serialization.value;

export namespace deluge::instruments::modern::codec {

/// @brief Writes @p tone into the sound's @p map: `"shaper"` and `"filterAmp"`, each only when not its default, so a
/// sound on None and SvfAmp saves as it did before the tone stages.
void encode_tone(const audio::pool::ToneSound& tone, serialization::Value& map);

/// @brief Reads `"shaper"` and `"filterAmp"` from @p map into @p tone, keeping a field whose key is missing or whose
/// word is unknown.
void decode_tone(const serialization::Value& map, audio::pool::ToneSound& tone);

} // namespace deluge::instruments::modern::codec
