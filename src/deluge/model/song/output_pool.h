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

#include "project/topology/ids.h"

import std.compat;

enum class OutputType : uint8_t;
class MIDIInstrument;
class Output;
class Song;

namespace deluge::model {

/// @brief A chain of outputs linked through Output::next, walked as a range of Output*.
class OutputChain : public std::ranges::view_interface<OutputChain> {
public:
	class iterator {
	public:
		using value_type = Output*;
		using difference_type = std::ptrdiff_t;
		iterator() = default;
		explicit iterator(Output* at) noexcept : at_{at} {}
		[[nodiscard]] Output* operator*() const noexcept { return at_; }
		iterator& operator++() noexcept;
		iterator operator++(int) noexcept {
			iterator was = *this;
			++*this;
			return was;
		}
		[[nodiscard]] bool operator==(const iterator&) const = default;
		[[nodiscard]] bool operator==(std::default_sentinel_t /*end*/) const noexcept { return at_ == nullptr; }

	private:
		Output* at_{nullptr};
	};

	OutputChain() = default;
	explicit OutputChain(Output* first) noexcept : first_{first} {}
	[[nodiscard]] iterator begin() const noexcept { return iterator{first_}; }
	[[nodiscard]] std::default_sentinel_t end() const noexcept { return std::default_sentinel; }
	/// @return The chain's first output, or nullptr when it is empty.
	[[nodiscard]] Output* head() const noexcept { return first_; }

private:
	Output* first_{nullptr};
};

/// @brief Every output a song holds off its track list, newest first: an edited instrument kept so the browser can
/// wake it, and an output an undo step holds (its track deleted, or not yet made) so the step can put it back. A step
/// holds an output by its track's id; the browser wakes only an output no step holds. The render walks the chain, so
/// it changes only with the render held off. One spare MIDI instrument is kept apart from the chain, for a new MIDI
/// track to take whatever its channel.
class OutputPool {
public:
	OutputPool() = default;
	OutputPool(const OutputPool&) = delete;
	OutputPool& operator=(const OutputPool&) = delete;
	~OutputPool() = default;

	/// @brief Parks @p output, newest first: it has no active clip, and is no longer in a valid state.
	void park(::Song& song, Output& output);
	/// @brief Takes @p output off the chain, or out of the hand-in, handing it back to the caller.
	/// @return @p output, or nullptr when the pool holds it neither way.
	[[nodiscard]] Output* unpark(::Song& song, Output& output);
	/// @return The output with the track id @p id the pool holds, parked or handed in, or nullptr.
	[[nodiscard]] Output* find(project::TrackId id) const;
	/// @brief Holds @p output, off every list, without parking it: one the song is about to list (a new or woken
	///        output), or one the list just let go of (its track gone) for its caller to take. The render never sees
	///        it here, and nothing about the output changes.
	void hand_in(Output& output);
	/// @brief Parks every output still handed in: an operation's end, a track gone with no caller taking its output.
	void park_handed_in(::Song& song);
	/// @return Whether @p output is parked.
	[[nodiscard]] bool is_parked(const Output& output) const;
	/// @return Whether the pool has @p output: handed in, or parked.
	[[nodiscard]] bool has(const Output& output) const;
	/// @return Every parked output, newest first.
	[[nodiscard]] OutputChain parked() const noexcept { return OutputChain{first_}; }
	/// @return The parked outputs no step holds, newest first: the only ones the browser and the lister see.
	[[nodiscard]] auto wakeable() const {
		return parked() | std::views::filter([this](const Output* output) { return !held(*output); });
	}
	/// @return Whether a version retains @p output (the track store's retains on its track).
	[[nodiscard]] bool held(const Output& output) const;

	/// @brief Keeps @p instrument as the spare MIDI instrument, letting go of the one kept before.
	void keep_spare_midi(MIDIInstrument& instrument);
	/// @brief The spare MIDI instrument, on @p channel and @p suffix, handed back to the caller.
	/// @return It, or nullptr when none is kept.
	[[nodiscard]] MIDIInstrument* take_spare_midi(int32_t channel, int32_t suffix);

	/// @brief The outputs of @p song's tracks stay parked, and out of the browser's reach, while a version retains
	///        their tracks (the track store's retains); the last retain going settles one (released()).
	void follow_retains(::Song& song);
	/// @brief The last retain on @p id went: a parked output with that id is settled, kept when an edited instrument
	///        would be today, else deleted.
	void released(::Song& song, project::TrackId id);
	/// @brief Settles every parked output no step holds.
	void let_go_unheld_unparkable(::Song& song);
	/// @brief Deletes the unheld parked instrument of @p type named @p name (a save over its preset): nothing when
	///        none is parked.
	void let_go_named(::Song& song, OutputType type, const char* name);
	/// @brief Deletes every parked output and the spare MIDI instrument: the song goes, or drops what it keeps.
	void let_go_all(::Song& song);

	/// @return The memory the parked output with track id @p id holds, for the undo budget (its object, a synth's
	///         state and a kit's drums; not samples); 0 when none is parked.
	[[nodiscard]] std::size_t memory_bytes(project::TrackId id) const noexcept;

private:
	/// @brief Gives the unheld parked @p output today's fate: kept when it is an edited synth, kit or MIDI instrument
	///        (a MIDI one as the spare), else deleted.
	void settle(::Song& song, Output& output);
	/// @brief Takes @p output off the chain, with the render held off; it must be parked.
	void unlink(::Song& song, Output& output);

	Output* first_{nullptr};
	std::vector<Output*> handed_in_; ///< Outputs off every list the pool holds without parking them (hand_in()).
	MIDIInstrument* spare_midi_{nullptr};
	/// @brief The track store's released follower, bound to its song by follow_retains().
	struct Released {
		OutputPool* pool;
		::Song* song;
		void operator()(project::TrackId id) const { pool->released(*song, id); }
	};
	Released released_{.pool = this, .song = nullptr};
};

/// @return The outputs of @p listed, then those of @p parked, as one range of Output*.
[[nodiscard]] inline auto chained(OutputChain listed, OutputChain parked) {
	return std::views::join(std::array{listed, parked});
}

} // namespace deluge::model
