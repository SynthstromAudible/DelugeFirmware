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

export module deluge.serialization.json:escape;

import std;

export namespace deluge::serialization {

/// @brief @p text as the body of a JSON string (no quotes), every byte 7-bit.
///
/// `"`, `\`, newline, return and tab take their short escapes; other control characters `\u00xx`; UTF-8 sequences are
/// decoded and written as `\uXXXX` (lowercase hex), a code point above U+FFFF as a surrogate pair. Each byte of an
/// invalid, overlong, surrogate or truncated sequence is written as `�`.
/// @param text The text.
/// @return The escaped text.
[[nodiscard]] std::string json_escaped(std::string_view text);

} // namespace deluge::serialization
