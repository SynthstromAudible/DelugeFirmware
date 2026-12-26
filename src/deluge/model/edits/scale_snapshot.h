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

#include "base/error.h"
#include "model/edits/scale_change_request.h"

import std.compat;

class Song;

namespace deluge::edits {

struct Context;

/// @brief What a scale change replaced that no record holds: the key, and each melodic clip's scroll. The rows'
///        pitches, notes and presence, the clips' scale modes and their colours, are the step's pairs.
///
/// A row a merge took away comes back by its pair, made again with no expression set: the snapshot keeps the row's
/// set under its id and trades it back in once the pairs have made the row (an undo), or out before they drop it (a
/// redo).
class ScaleSnapshot {
public:
	ScaleSnapshot(ScaleSnapshot&& other) noexcept;
	ScaleSnapshot& operator=(ScaleSnapshot&& other) noexcept;
	ScaleSnapshot(const ScaleSnapshot&) = delete;
	ScaleSnapshot& operator=(const ScaleSnapshot&) = delete;
	~ScaleSnapshot();

	/// @brief Applies @p request to the song, recording what it replaces.
	/// @return The state before it; none when there was no room to record it (the change is made, with no undo); or
	///         the error, with nothing changed (a scale the notes in use cannot be mapped onto).
	[[nodiscard]] static std::expected<std::optional<ScaleSnapshot>, Error> record(Context& ctx,
	                                                                               const ScaleChangeRequest& request);

	/// @brief Puts the song back to this snapshot's state, which it consumes.
	/// @return The state it replaced, which restores what this undid; none when there was no room to record that (this
	///         is restored, with no way back).
	[[nodiscard]] std::optional<ScaleSnapshot> restore(Context& ctx) &&;

	/// @brief Takes in @p later, the snapshot of a change made after this one's, so that restoring this one alone
	///        undoes both: the clips this one had left alone are added, and the sets of rows @p later's change took
	///        out.
	/// @return False when there was no room.
	[[nodiscard]] bool absorb(ScaleSnapshot&& later);

	/// @brief Puts back the scale mode alone, ahead of restore(), which puts it back again with the rest.
	void put_back_mode(::Song& song) const;

	/// @return Whether restoring puts kept sets back into rows the step's pairs make first (it follows them).
	[[nodiscard]] bool follows_pairs() const noexcept;
	/// @return Whether restoring takes kept sets out of rows the step's pairs then drop (it leads them).
	[[nodiscard]] bool leads_pairs() const noexcept;

	/// @return The bytes it holds, itself included, for the undo budget.
	[[nodiscard]] std::size_t memory_bytes() const noexcept;

private:
	struct Held;
	explicit ScaleSnapshot(std::unique_ptr<Held> held) noexcept;

	std::unique_ptr<Held> held_;
};

} // namespace deluge::edits
