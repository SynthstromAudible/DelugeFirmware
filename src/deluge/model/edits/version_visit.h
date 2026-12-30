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
#include "model/edits/edit.h"
#include "model/edits/reversible_edit.h"
#include "modulation/action/action_type.h"
import std.compat;

class Action;
namespace deluge::project {
struct CapturedVersions;
}
class ActionLogger;
class Song;

namespace deluge::edits {

/// What a visit's cancel left.
enum class VisitCancel : uint8_t {
	PutBack, ///< Everything the visit wrote is as it found it.
	Partly,  ///< A part another step changed since stands; the rest is put back.
	Dropped, ///< A history wipe let go of the visit: nothing was put back, and nothing is held.
};

/// Whether undo and redo may run while a visit is open.
enum class VisitReversion : uint8_t {
	Allowed, ///< They run; the visit's put-back meets what they changed part by part.
	Refused, ///< Refused while it is open: its owner's target must not change under it (a running take's).
};

/// @brief A visit's undo step, held off the history while the visit is open: what the visit writes goes into it, and
///        the steps other gestures make meanwhile stand as their own. A commit links it as the history's newest step,
///        after those; a cancel puts back what it holds part by part, a part changed since standing.
///
/// Only the visit's own writes are noted: write() and noting() open a transaction for their call alone. Undo and
/// redo are not refused while a visit is open, unless it was opened as one that refuses them (VisitReversion).
class VersionVisit {
public:
	explicit VersionVisit(ActionType type, VisitReversion reversion = VisitReversion::Allowed)
	    : type_{type}, reversion_{reversion} {}
	VersionVisit(const VersionVisit&) = delete;
	VersionVisit& operator=(const VersionVisit&) = delete;
	VersionVisit(VersionVisit&&) = delete;
	VersionVisit& operator=(VersionVisit&&) = delete;
	/// An open visit is cancelled.
	~VersionVisit();

	/// @brief [interaction] Opens the visit on @p song, its held step made empty; nothing when it is open already.
	/// @return Whether it is open: false with no room for the held step.
	bool open(::Song& song);
	/// @return Whether the visit is open: opened, neither committed nor cancelled, and no history wipe since.
	[[nodiscard]] bool is_open() const noexcept { return held_ != nullptr; }
	/// @return Whether undo and redo are refused while it is open.
	[[nodiscard]] bool refuses_reversion() const noexcept { return reversion_ == VisitReversion::Refused; }

	/// @brief Applies @p edit, a forward write, now, recorded in the held step rather than the history.
	/// @return The edit's error; Error::UNSPECIFIED with the visit not open.
	[[nodiscard]] Error write(Context& ctx, Edit& edit);
	/// @brief Applies @p edit now, its inverse (or, for a versioned edit, its versions) recorded in the held step.
	/// @return The edit's error; Error::UNSPECIFIED with the visit not open.
	[[nodiscard]] Error apply(Context& ctx, ReversibleEdit& edit);
	/// @brief Runs @p fn under a transaction whose noted versions go into the held step: for writes made through
	///        helpers that fold what they write (a setup write, setting_edit.h's settingFor).
	/// @return @p fn's error; Error::UNSPECIFIED with the visit not open, @p fn not run.
	Error noting(::Song& song, const std::function<Error()>& fn);
	/// @brief Takes the open preview's step, the history's newest, into the held step ahead of what it holds, and
	///        closes the preview without committing it: the preview's redo history comes back.
	/// @return Whether a step was taken: false with no preview open, or a newest step not the preview's.
	[[nodiscard]] bool adopt_newest();

	/// @brief Adds @p pairs, record versions a write noted in a transaction of its own, to the held step; nothing with
	///        the visit not open.
	void record(project::CapturedVersions pairs);
	/// @brief [interaction] Links the held step as the history's newest, ending the redo history; a held step that
	///        holds nothing is freed. Closes the visit.
	/// @return The linked step's id (Action::id); 0 when none was linked (it held nothing, or the visit was not open).
	uint32_t commit();
	/// @brief [interaction] Puts back what the held step holds, newest first, part by part, and frees it. Closes the
	///        visit.
	VisitCancel cancel();

private:
	friend class ::ActionLogger;
	/// @brief A history wipe: the held step is freed, nothing put back.
	void drop() noexcept;

	ActionType type_;
	VisitReversion reversion_;
	::Song* song_{nullptr};
	Action* held_{nullptr};
	bool dropped_{false};
	VersionVisit* next_open_{nullptr}; ///< The next open visit, in the history's list of them.
};

/// Where a gesture's reversible edit lands: a step it opens or joins, or an open visit's held step.
using Landing = std::variant<StepOpening, VersionVisit*>;

/// @brief Applies @p edit where @p where says: in the step a StepOpening opens or joins, or in a visit's held step.
/// @return The edit's error; Error::UNSPECIFIED for a null visit or one not open.
[[nodiscard]] Error apply(Context& ctx, ReversibleEdit& edit, const Landing& where);

} // namespace deluge::edits
