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

export module deluge.instruments.classic.types:lfo_type;

import std.compat;

export namespace deluge::instruments::classic::types {

/// @brief An LFO's shape.
enum class LFOType : uint8_t {
	Sine,
	Triangle,
	Square,
	Saw,
	SampleAndHold,
	RandomWalk,
	Warbler,
};

/// @brief Whether a transport resync of a synced LFO keeps its random waves' state or starts them afresh (playback
/// start, a song swap).
enum class LfoResync : uint8_t { KeepState, ResetState };

} // namespace deluge::instruments::classic::types
