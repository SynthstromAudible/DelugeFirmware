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

#include "model/edits/reversible_edit.h"
#include "modulation/action/action_type.h"

import std.compat;

namespace deluge::edits {

/// What a preview's cancel left.
enum class PreviewCancel : uint8_t {
	Restored, ///< The song and its history as the preview found them, the redo history back.
	Stands,   ///< What it landed stands as steps (another gesture's step came after, or an undo was refused).
	PutBack,  ///< A history wipe let go of what it landed before it: whoever opened it puts that back.
};

/// @brief A browser's preview: what it lands while open is one undo step once it commits, and nothing once it is
///        cancelled. Its step is the history's newest, held by the preview's run; the redo history is set aside while
///        it is open (ActionLogger::open_preview), so a cancel gives it back as the browser found it.
///
/// One preview is open at a time: opening one commits any other. Undo and redo are refused while one is open.
class PreviewScope {
public:
	PreviewScope() = default;
	PreviewScope(const PreviewScope&) = delete;
	PreviewScope& operator=(const PreviewScope&) = delete;
	PreviewScope(PreviewScope&&) = delete;
	PreviewScope& operator=(PreviewScope&&) = delete;
	~PreviewScope();

	/// @brief [interaction] Opens the preview, its step of @p type: the redo history is set aside.
	void open(ActionType type);
	/// @return Whether the preview is open: opened, neither committed nor cancelled, and no history wipe since.
	[[nodiscard]] bool is_open() const noexcept;
	/// @return The step the preview's edits open, or join while it is the newest: with none to open, the history
	///         breaks, as a track gesture's does.
	[[nodiscard]] StepOpening step() const noexcept;
	/// @return The step of the preview open now, for work it runs that holds no scope of its own (a folder import);
	///         none with none open.
	[[nodiscard]] static std::optional<StepOpening> open_step() noexcept;
	/// @return The run the preview's step holds.
	[[nodiscard]] RunKey run() const noexcept { return RunKey{.key = MergeKey::Preview, .scope = serial_}; }
	/// @return Whether the history's newest step is the preview's: something landed, and nothing came after it.
	[[nodiscard]] bool landed() const;
	/// @brief [interaction] The selection stands: what landed is one step, which ends the redo history; with nothing
	///        landed the redo history comes back. Closes the preview, and the drums it kept whole settle; nothing when
	///        it is not open.
	void commit();
	/// @brief [interaction] Nothing was chosen: the steps the preview opened are undone when they are all the history
	///        holds since it opened, their redo dropped, and the set-aside redo history comes back. Closes the preview,
	///        and the drums it kept whole settle.
	/// @return Restored, Stands when another gesture's step came among them or an undo was refused (they stand as
	///         steps, and the redo history goes, as after any new step), or PutBack when a history wipe let go of the
	///         preview: what it landed after the wipe is undone, what it landed before is the opener's to put back.
	PreviewCancel cancel();

private:
	/// @brief The cancel's undo of what the preview landed, its scope already closed.
	PreviewCancel cancel_steps();
	/// @brief [interaction] Settles the drums the song keeps whole while a preview is open (settle_kept_drums).
	static void settle();
	/// @brief Undoes the preview's steps newer than @p anchor, newest first.
	/// @return False, with nothing undone, when one of them is another gesture's or its undo is refused.
	bool undo_own_steps(uint32_t anchor) const;

	ActionType type_{};
	uint32_t serial_{};
	bool opened_{false}; ///< Opened, and neither committed nor cancelled since.
};

} // namespace deluge::edits
