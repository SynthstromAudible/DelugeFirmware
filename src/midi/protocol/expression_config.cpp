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

module deluge.midi.protocol;
import std.compat;

namespace deluge::midi {

ExpressionConfig ExpressionConfig::mpe_port() {
	constexpr uint8_t kLowerLast = 7;
	constexpr uint8_t kUpperLast = 8;
	ExpressionConfig config;
	for (const Direction direction : {Direction::In, Direction::Out}) {
		(void)config.set_zones(direction, kLowerLast, kUpperLast);
	}
	return config;
}

} // namespace deluge::midi
