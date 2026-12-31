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
/// @file
/// @brief A note row's params in a box of their own: a row-list edit moves the row, never the box, so a player or a
/// published table can hold the box's address across it, and a deleted row's box outlives every table naming it.

#include "modulation/params/param_manager.h"

import std;

namespace deluge::model {

class RowPublishing;

/// A row's param manager, in a box no row-list edit moves. Linked through itself while retired, so retiring it
/// allocates nothing.
struct RowParams {
	ParamManagerForTimeline manager;
	/// The publishing whose tables named the box (ClipRows::build()), or none: a table may hold its address.
	RowPublishing* tabled_by{};
	/// While retired: the box retired before it (RowPublishing::retire_params()).
	RowParams* older_retired{};
	/// While retired: the first batch serial that names it no more.
	uint32_t retire_after{};
};

/// @brief [any tier] Destroys @p box, its collections with it, and frees it: nothing reaches it any more.
void destroy_row_params(RowParams& box) noexcept;

/// @brief [any tier] Lets go of @p box as its row goes: destroyed at once unless a live publishing's table may name
///        it (RowParams::tabled_by), then retired by that publishing (RowPublishing::retire_params(), on the
///        interaction tier) until the render takes a batch that names it no more; its expression set goes at once,
///        marked gone (retire_row_set()), as the row does. Off the interaction tier such a
///        box is kept (a contract failure, E493), as retire_row_set() keeps a set. It runs from SRAM: a row's
///        destructor calls it.
void retire_row_params(RowParams& box) noexcept;

#ifdef DELUGE_HOST
/// @return [host] How many boxes a publishing has taken to retire since boot (RowPublishing::retire_params()).
[[nodiscard]] uint32_t retired_row_params() noexcept;
/// @return [host] How many drum changes of a row whose box a table names rebuilt the box in place, held, since boot:
///         no new box could be made, or the old drum has no key to park its lanes under, so its collections go with
///         the parking (NoteRow::setDrum()).
[[nodiscard]] uint32_t row_params_swap_fallbacks() noexcept;
/// @brief [host] Counts a drum change that rebuilt its tabled box in place.
void note_row_params_swap_fallback() noexcept;
#endif

/// The owning handle a note row holds its box by: a move hands the box over and leaves the source holding none, so a
/// row's box goes with the row wherever the list moves it.
class RowParamsHandle {
public:
	/// @brief Makes a box of empty params, in SDRAM. Throws deluge::exception::BAD_ALLOC where there is no memory,
	///        as a row's copy does.
	RowParamsHandle();
	RowParamsHandle(const RowParamsHandle&) = delete;
	RowParamsHandle& operator=(const RowParamsHandle&) = delete;
	RowParamsHandle(RowParamsHandle&& other) noexcept : box_{std::exchange(other.box_, nullptr)} {}
	RowParamsHandle& operator=(RowParamsHandle&& other) noexcept {
		if (this != &other) {
			release();
			box_ = std::exchange(other.box_, nullptr);
		}
		return *this;
	}
	~RowParamsHandle() { release(); }

	/// @return The box; none for a handle moved from.
	[[nodiscard]] RowParams* get() const noexcept { return box_; }
	[[nodiscard]] RowParams* operator->() const noexcept { return box_; }

private:
	void release() noexcept {
		if (RowParams* box = std::exchange(box_, nullptr)) {
			retire_row_params(*box);
		}
	}
	RowParams* box_;
};

} // namespace deluge::model
