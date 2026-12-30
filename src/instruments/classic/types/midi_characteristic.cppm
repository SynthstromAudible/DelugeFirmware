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

export module deluge.instruments.classic.types:midi_characteristic;

export namespace deluge::instruments::classic::types {

/// @brief What a voice remembers of the MIDI that started it, by index: the note before the arpeggiator, and the
/// channel it came on. Int-sized, as the app's was (its holders' layouts stay as they were).
enum class MidiCharacteristic {
	Note,
	Channel,
};

} // namespace deluge::instruments::classic::types
