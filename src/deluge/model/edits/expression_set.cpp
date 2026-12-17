#include "model/edits/expression_set.h"

#include "base/error.h"
#include "definitions_cxx.hpp"
#include "model/action/action.h"
#include "model/action/action_logger.h"
#include "model/edits/edit.h"
#include "model/edits/reversible_edit.h"
#include "model/project_bridge/param_stack.h"
#include "model/song/song.h"
#include "modulation/action/action_type.h"
#include "playback/recording_pass.h"
#include "project/param_address.h"
#include <expected>
#include <optional>

namespace deluge::edits {

std::expected<Inverse, Error> HoldExpressionSet::apply(Context& ctx) {
	const std::optional<bridge::ExpressionHold> hold = bridge::hold_expression_set(ctx.song, lane_, held_, made_);
	if (!hold) {
		return std::unexpected(held_ ? Error::INSUFFICIENT_RAM : Error::BUG);
	}
	// A set this edit made is taken back by its undo while it still holds the ranges it was made with.
	return make_inverse<HoldExpressionSet>(lane_, hold->before,
	                                       held_ && !hold->before ? std::optional{hold->ranges} : std::nullopt);
}

bool make_expression_set(::Song& song, const project::ParamAddress& lane) {
	if (!bridge::expression_set_missing(song, lane)) {
		return true;
	}
	// The edit that needs it is the open step, whatever its type; with none open, a parameter change's.
	Action* step = actionLogger.firstAction[BEFORE];
	if (step == nullptr || !step->openForAdditions) {
		const ActionType type = actionLogger.getParameterChangeActionType();
		step = type == ActionType::RECORD ? actionLogger.step_for(type, playback::current_pass())
		                                  : actionLogger.getNewAction(type, ActionAddition::ALLOWED);
	}
	Context ctx{song, song.project};
	HoldExpressionSet edit{lane, true};
	return apply(ctx, edit, step) == Error::NONE && !bridge::expression_set_missing(song, lane);
}

} // namespace deluge::edits
