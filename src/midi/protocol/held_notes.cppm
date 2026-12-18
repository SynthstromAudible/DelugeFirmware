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

export module deluge.midi.protocol:held_notes;
import std.compat;

import deluge.midi.wire;

export namespace deluge::midi {

/// @brief The notes a receiver holds on one input: set by a note-on, cleared by its note-off (a note-on of velocity 0
/// included) and by All Notes Off of value 0 on its channel, which is all a receiver acts on. 16 channels × 128 bits.
class HeldNotes {
public:
	static constexpr uint8_t kChannels = 16;
	static constexpr uint8_t kNotes = 128;

	constexpr void feed(const Message& message) {
		if (message.channel >= kChannels) {
			return;
		}
		switch (message.kind) {
		case Kind::NoteOn:
			if (message.data2 != 0) {
				set(message.channel, message.data1);
			}
			else {
				reset(message.channel, message.data1);
			}
			break;
		case Kind::NoteOff:
			reset(message.channel, message.data1);
			break;
		case Kind::ControlChange:
			if (message.data1 == kAllNotesOff && message.data2 == 0) {
				clear(message.channel);
			}
			break;
		default:
			break;
		}
	}

	[[nodiscard]] constexpr bool held(uint8_t channel, uint8_t note) const {
		return (notes_[channel][note / kWordBits] >> (note % kWordBits) & 1u) != 0;
	}

	/// @brief Calls @p f with each note held on @p channel, lowest first.
	template <class F>
	constexpr void for_each(uint8_t channel, F f) const {
		for (uint8_t w = 0; w < kWords; w++) {
			for (uint64_t bits = notes_[channel][w]; bits != 0; bits &= bits - 1) {
				f(static_cast<uint8_t>(w * kWordBits + std::countr_zero(bits)));
			}
		}
	}

	constexpr void clear(uint8_t channel) { notes_[channel] = {}; }

private:
	static constexpr uint8_t kAllNotesOff = 123;
	static constexpr uint8_t kWordBits = 64;
	static constexpr uint8_t kWords = kNotes / kWordBits;

	constexpr void set(uint8_t channel, uint8_t note) {
		notes_[channel][note / kWordBits] |= uint64_t{1} << (note % kWordBits);
	}
	constexpr void reset(uint8_t channel, uint8_t note) {
		notes_[channel][note / kWordBits] &= ~(uint64_t{1} << (note % kWordBits));
	}

	std::array<std::array<uint64_t, kWords>, kChannels> notes_{};
};

} // namespace deluge::midi
