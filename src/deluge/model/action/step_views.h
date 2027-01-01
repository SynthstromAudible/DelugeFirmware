#pragma once

#include "definitions_cxx.hpp"
#include "modulation/action/action_type.h"
#include "project/topology/ids.h"
import std.compat;

namespace deluge::model {

/// @brief A revert, as the UI's step views hear of it: the step, the way it goes and what the revert asked for.
struct RevertNote {
	uint32_t step;                               ///< the step's id (`Action::id`)
	TimeType time;                               ///< BEFORE for an undo, AFTER for a redo
	ActionType type;                             ///< the step's type
	std::optional<project::ClipId> current_clip; ///< the clip current when the step opened; none for no clip
	bool navigate;        ///< take the user back to where the step was made (undo, redo and a pattern's preview scroll)
	bool update_visually; ///< the revert shows (an edit reverting its own last step inside a gesture does not)
};

/// @brief Where each undo step was made and what the user saw then: the UI keeps it, by step id, and takes the user
///        back there on undo and redo. The logger holds none of it; it tells the views each step it opens, updates and
///        drops, and calls them on each side of a step's records as it reverts them. Installed by the UI
///        (`ActionLogger::set_step_views`); with none installed, a revert brings back only the step's current clip.
class StepViews {
public:
	virtual ~StepViews() = default;
	/// @brief Step @p step opened: the view now is its view before (and, until updated, after) it.
	/// @return Whether there was room to keep it; with none the step does not open.
	[[nodiscard]] virtual bool opened(uint32_t step) = 0;
	/// @brief Step @p step took more: the view now is its view after it.
	virtual void updated(uint32_t step) = 0;
	/// @brief Step @p step made or took away a clip: its clip views' scroll, before and after, is the start.
	virtual void clip_scroll_home(uint32_t step) = 0;
	/// @brief Step @p step opened after it moved instrument clip @p clip's rows: @p y_scroll is its scroll before it.
	///        The edit moved that scroll with its rows, so every revert of the step puts it back, one that does not
	///        navigate too.
	virtual void clip_y_scroll_before(uint32_t step, project::ClipId clip, int32_t y_scroll) = 0;
	/// @brief Step @p step is gone: nothing reverts it again.
	virtual void dropped(uint32_t step) = 0;
	/// @return The bytes kept for step @p step, which count against the undo budget with the step's own.
	[[nodiscard]] virtual std::size_t memory_bytes(uint32_t step) const = 0;
	/// @brief The step at the head of either list changed: the newest, or the next to redo.
	virtual void heads_changed() = 0;
	/// @brief @p note's step is about to revert: what of its view comes back before its records do.
	virtual void reverting(const RevertNote& note) = 0;
	/// @brief @p note's step has reverted: what of its view comes back after its records.
	virtual void reverted(const RevertNote& note) = 0;
};

} // namespace deluge::model
