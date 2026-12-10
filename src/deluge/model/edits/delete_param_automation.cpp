#include "model/edits/delete_param_automation.h"

#include "model/action/action_logger.h"
#include "model/edits/edit_cable.h"
#include "model/model_stack.h"
#include "model/project_bridge/param_stack.h"
#include "modulation/automation/auto_param.h"
#include "modulation/automation/lane_ops.h"

namespace deluge::edits {

Error DeleteParamAutomation::apply(Context& ctx) {
	const std::optional<bridge::LaneTarget> lane = lane_for(ctx.song, address_, resolve_);
	if (!lane) {
		return Error::UNSPECIFIED;
	}
	// Open the AUTOMATION_DELETE Action, then deleteAutomation, which records the undo Consequence into it
	// (recordParamChangeIfNotAlreadySnapshotted, stealData=true).
	Action* action = actionLogger.getNewAction(ActionType::AUTOMATION_DELETE, addition_);
	automation::delete_automation(*lane, action);
	settleCableDepth(*lane);
	return Error::NONE;
}

} // namespace deluge::edits
