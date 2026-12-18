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

export module deluge.midi.protocol:member_channel_allocator;
import std.compat;

export namespace deluge::midi {

/// @brief What the caller knows about the notes it is already sending, for one choice of member channel.
struct ChannelUsage {
	/// @brief The notes held on each output channel.
	std::array<uint8_t, 16> notes_active{};
	/// @brief The output channel of a held note that came in on the same input member channel as the new one, if any:
	/// grouping with it is the next best thing to a channel of its own.
	std::optional<uint8_t> shared_input_channel;
};

/// @brief Chooses the output member channel for a new MPE note, by the MPE specification's guidelines, and keeps each
/// channel's history (its last note and when that note ended).
///
/// The note-off order is the caller's clock, passed in: one 16-bit counter, wrapping, shared by everything that sends.
class MemberChannelAllocator {
public:
	static constexpr int16_t kNoNote = 32767;

	/// @brief The channel in [@p lowest, @p highest] for @p note:
	/// 1. the first channel whose last note was this note;
	/// 2. otherwise the one with the fewest notes held, then the longest since its note-off, the lowest on a tie;
	/// 3. and if that one already holds notes, the shared input channel instead, when there is one.
	/// An empty range gives @p lowest.
	[[nodiscard]] constexpr uint8_t pick(uint8_t lowest, uint8_t highest, int16_t note, const ChannelUsage& usage,
	                                     uint16_t now_order) const {
		uint8_t chosen = lowest;
		uint32_t best = 0;
		for (uint8_t c = lowest; c <= highest && c < kChannels; c++) {
			if (history_[c].last_note == note) {
				chosen = c;
				break;
			}
			const auto since_note_off = static_cast<uint16_t>(now_order - history_[c].note_off_order);
			const uint32_t goodness = (static_cast<uint32_t>(256 - usage.notes_active[c]) << 16) | since_note_off;
			if (goodness > best) {
				chosen = c;
				best = goodness;
			}
		}
		if (usage.notes_active[chosen] != 0 && usage.shared_input_channel) {
			chosen = *usage.shared_input_channel;
		}
		return chosen;
	}

	/// @brief Records that @p note on @p channel ended at @p order.
	constexpr void note_off(uint8_t channel, int16_t note, uint16_t order) {
		history_[channel] = {.last_note = note, .note_off_order = order};
	}

	[[nodiscard]] constexpr int16_t last_note(uint8_t channel) const { return history_[channel].last_note; }

private:
	static constexpr uint8_t kChannels = 16;

	struct History {
		int16_t last_note = kNoNote;
		uint16_t note_off_order = 0;
	};
	std::array<History, kChannels> history_{};
};

} // namespace deluge::midi
