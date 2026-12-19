#pragma once
/// @file
/// @brief The undo steps a user's gesture opens: a setting write's, a run of turns on one setting joining one step, and
/// a learn's. An edit applied with no opening is no gesture's (a setup write, a load's naming): its records fold into
/// the newest step (fold_into_newest).

#include "base/error.h"
#include "model/action/action_logger.h"
#include "model/edits/edit.h"
#include "model/edits/reversible_edit.h"
#include "modulation/action/action_type.h"

import std.compat;

namespace deluge::edits {

/// @return A run serial no write has had before.
[[nodiscard]] uint64_t next_setting_run();

namespace setting_run_detail {
/// @return How many runs were ended (end_setting_run()): a run of an id is the last write's only while it is unchanged.
[[nodiscard]] uint64_t& ended();
} // namespace setting_run_detail

/// @brief The run a setting write of @p id belongs to: the last write's of its kind, when it was of the same @p id and
/// no run was ended since, else a new one. A run of writes of one setting is one undo step; a write of another starts
/// the next. A write of another kind between them breaks the run only where it opened a step of its own: a step joins
/// a run only while it is the newest step holding it (StepOpening::join_same_scope_only).
/// @param id What the write is of (its owner and path), equality-comparable.
template <class Id>
[[nodiscard]] uint64_t setting_run(const Id& id) {
	static std::optional<Id> last;
	static uint64_t serial = 0;
	static uint64_t ended = 0;
	if (!last || !(*last == id) || ended != setting_run_detail::ended()) {
		last = id;
		serial = next_setting_run();
		ended = setting_run_detail::ended();
	}
	return serial;
}

/// @brief Ends the run under way: the next setting write starts a step of its own, though it is of the same setting (a
/// menu closed and opened again between them).
void end_setting_run();

/// @return The step a user's setting write of the run @p run (from setting_run()) opens, or joins while it holds the
/// run: a menu's turn, a knob's push, a range added.
[[nodiscard]] StepOpening setting_step(uint64_t run);

/// A learn's or unlearn's undo step: its own, never part of a run, wherever it was made (a pad's learn is the root
/// view's, a knob's the menu's).
inline constexpr StepOpening kLearnStep{
    .type = ActionType::SETTING_EDIT, .addition = ActionAddition::NOT_ALLOWED, .from_menu = true};

/// @brief Applies @p edit in @p ctx as the step @p step opens, or, with none, as no gesture's write (apply(ctx, edit)).
[[nodiscard]] Error apply(Context& ctx, Edit& edit, const std::optional<StepOpening>& step);

} // namespace deluge::edits
