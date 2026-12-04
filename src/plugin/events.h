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

#pragma once

#include "plugin/types/param.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <variant>

/// @file
/// @brief The events a host sends an instrument in a block and the ones it sends back, with CLAP's meanings: a note
/// is named by the host's note id and by its port, channel and key; -1 in any of them is a wildcard.
namespace deluge::plugin {

using NoteId = int32_t;                ///< The host's id for one note, or kAnyNote.
inline constexpr NoteId kAnyNote = -1; ///< Every note matching the other fields.
inline constexpr int16_t kAnyKey = -1; ///< Every key, channel or port.

/// @brief The note expressions the Deluge sends (CLAP's tuning, brightness and pressure).
enum class ExpressionDim : uint8_t {
	TUNING,     ///< MPE X: semitones, −128 to 128, added to the key.
	BRIGHTNESS, ///< MPE Y: 0 to 1.
	PRESSURE,   ///< MPE Z: 0 to 1.
};

/// @brief A note starts.
struct NoteOn {
	NoteId note_id = kAnyNote; ///< The host's id for the note.
	int16_t port = 0;          ///< The note port it arrived on.
	int16_t channel = 0;       ///< MIDI channel, 0 to 15.
	int16_t key = 60;          ///< MIDI key, 0 to 127.
	float velocity = 1.f;      ///< 0 to 1.
};
/// @brief A note is released.
struct NoteOff {
	NoteId note_id = kAnyNote; ///< The note, or kAnyNote to match by port, channel and key.
	int16_t port = kAnyKey;    ///< Its port, or kAnyKey.
	int16_t channel = kAnyKey; ///< Its channel, or kAnyKey.
	int16_t key = kAnyKey;     ///< Its key, or kAnyKey.
	float velocity = 0.f;      ///< Release velocity, 0 to 1.
};
/// @brief A note stops at once (a choke, a voice the host takes away), with a one-block fade.
struct NoteChoke {
	NoteId note_id = kAnyNote; ///< The note, or kAnyNote to match by port, channel and key.
	int16_t port = kAnyKey;    ///< Its port, or kAnyKey.
	int16_t channel = kAnyKey; ///< Its channel, or kAnyKey.
	int16_t key = kAnyKey;     ///< Its key, or kAnyKey.
};
/// @brief One note's expression changes.
struct NoteExpression {
	NoteId note_id = kAnyNote;                 ///< The note, or kAnyNote to match by port, channel and key.
	int16_t port = kAnyKey;                    ///< Its port, or kAnyKey.
	int16_t channel = kAnyKey;                 ///< Its channel, or kAnyKey.
	int16_t key = kAnyKey;                     ///< Its key, or kAnyKey.
	ExpressionDim dim = ExpressionDim::TUNING; ///< Which expression.
	float value = 0.f;                         ///< In the dimension's range.
};
/// @brief A param's value.
struct ParamValue {
	ParamId id;                ///< The param.
	NoteId note_id = kAnyNote; ///< kAnyNote: the instrument's value.
	float value = 0.f;         ///< In the param's own range.
};
/// @brief A modulation amount added to a param; accepted and not yet applied.
struct ParamMod {
	ParamId id;                ///< The param.
	NoteId note_id = kAnyNote; ///< kAnyNote: every note.
	float amount = 0.f;        ///< In the param's units.
};
/// @brief Sent back: a note's last voice part has finished.
struct NoteEnd {
	NoteId note_id = kAnyNote; ///< The note.
	int16_t port = 0;          ///< Its port.
	int16_t channel = 0;       ///< Its channel.
	int16_t key = 0;           ///< Its key.
};

/// @brief The host's transport at a block's first sample.
struct Transport {
	float tempo = 120.f;     ///< Beats per minute.
	double beat = 0.0;       ///< Beats from the song's start.
	bool playing = false;    ///< The song plays.
	bool valid = false;      ///< The host gave a tempo; without one, 120 BPM.
	bool beat_valid = false; ///< The host gave its beat: an LFO may lock to it.
};

/// @brief What an event carries; the order is the variant index.
using EventBody = std::variant<NoteOn, NoteOff, NoteChoke, NoteExpression, ParamValue, ParamMod>;

/// @brief One event at a sample offset in its block.
struct Event {
	uint32_t offset = 0; ///< Samples from the block's start.
	EventBody body;      ///< What it carries.
};

/// @brief A block's events, at most N, in offset order (equal offsets in arrival order).
template <std::size_t N>
class EventList {
public:
	/// @brief Adds @p event in offset order.
	/// @return false (nothing added) when the list is full.
	bool push(const Event& event) {
		if (count_ == N) {
			return false;
		}
		const auto end = events_.begin() + static_cast<std::ptrdiff_t>(count_);
		const auto at = std::upper_bound(events_.begin(), end, event.offset,
		                                 [](uint32_t offset, const Event& e) { return offset < e.offset; });
		std::move_backward(at, end, end + 1);
		*at = event;
		++count_;
		return true;
	}
	/// @brief Empties the list.
	void clear() { count_ = 0; }
	/// @return The events, in offset order.
	[[nodiscard]] std::span<const Event> events() const { return {events_.data(), count_}; }

private:
	std::array<Event, N> events_{};
	std::size_t count_ = 0;
};

/// @brief The NoteEnds one block reports, at most N.
template <std::size_t N>
class NoteEnds {
public:
	/// @brief Adds @p end.
	/// @return false when full (the host never needs a NoteEnd to free anything).
	bool push(const NoteEnd& end) {
		if (count_ == N) {
			return false;
		}
		ends_[count_++] = end;
		return true;
	}
	/// @brief Empties the list.
	void clear() { count_ = 0; }
	/// @return The ends reported.
	[[nodiscard]] std::span<const NoteEnd> ends() const { return {ends_.data(), count_}; }

private:
	std::array<NoteEnd, N> ends_{};
	std::size_t count_ = 0;
};

} // namespace deluge::plugin
