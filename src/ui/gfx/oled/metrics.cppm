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
/// @brief OLED text metrics: the fonts' pitch and heights, and the code points they give to symbols outside ASCII.

export module deluge.ui.gfx.oled.metrics;
import std.compat;

export namespace deluge::ui::gfx::oled {

// Text-layout metric constants used by the UI toolkit.
inline constexpr int32_t kTextSpacingX = 6; // 5px glyph + 1px gap
inline constexpr int32_t kTextSpacingY = 9; // 7px glyph + 1px above and below
inline constexpr int32_t kTextSizeYUpdated = 7;
inline constexpr int32_t kTextTitleSpacingX = 9;
inline constexpr int32_t kTextTitleSizeY = 10;
inline constexpr int32_t kTextBigSizeY = 13;
inline constexpr int32_t kTextHugeSpacingX = 18;
inline constexpr int32_t kTextHugeSizeY = 20;

/// @brief The font's code point for the flat sign (♭). A byte, held as a `char` and compared only as one: its
///        numeric value differs between signed-char hosts and the device, so cast to `uint8_t` before an integer use.
inline constexpr char kFlatGlyph{'\x81'};

} // namespace deluge::ui::gfx::oled
