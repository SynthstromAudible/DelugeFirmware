#include "model/edits/paste_param_automation.h"

#include "base/error.h"
#include "model/action/action.h"
#include "model/action/action_logger.h"
#include "model/edits/edit.h"
#include "model/edits/edit_cable.h"
#include "model/edits/set_param_value.h"
#include "model/project_bridge/param_selection.h"
#include "modulation/action/action_type.h"
#include "modulation/automation/auto_param.h"
#include "modulation/automation/copied_param_automation.h"
#include "modulation/automation/lane_command.h"
#include "modulation/automation/lane_ops.h"
#include "modulation/automation/record_events.h"
#include "project/param_address.h"
import std.compat;

namespace deluge::edits {

PasteParamAutomation::PasteParamAutomation(project::ParamAddress address, int32_t startPos, int32_t endPos,
                                           float scaleFactor, CopiedParamAutomation* copied,
                                           SetParamValue::Resolve resolve)
    : PasteParamAutomation(address, startPos, endPos, scaleFactor, copied, resolve, ActionAddition::NOT_ALLOWED) {
}

Error PasteParamAutomation::apply(Context& ctx) {
	const std::optional<bridge::LaneTarget> lane = lane_for(ctx.song, address_, resolve_);
	if (!lane || lane->auto_param == nullptr) {
		return Error::UNSPECIFIED;
	}
	const bool isPatchCable = bridge::isCableCollection(lane->collection);
	const int32_t loopLength = automation::loop_length_of(*lane);
	// A region at or past the lane's end pastes nothing (#5425): no undo step, nothing posted
	if (startPos_ >= loopLength) {
		return Error::UNSPECIFIED;
	}
	// Open the step the paste goes in (edits::apply's frame holds the lane), then delegate to automation::paste.
	(void)actionLogger.getNewAction(ActionType::AUTOMATION_PASTE, addition_);
	automation::paste(*lane, startPos_, endPos_, scaleFactor_, copied_, isPatchCable, loopLength);
	if (copied_->nodes != nullptr && copied_->numNodes != 0) {
		deluge::modulation::postLaneCommand(
		    *lane,
		    {.kind = deluge::modulation::LaneCommand::Kind::PASTE,
			 .pos = startPos_,
			 .endPos = endPos_,
			 .loopLength = loopLength,
			 .scale = scaleFactor_,
			 .isPatchCable = isPatchCable,
			 .pasted = {.width = copied_->width,
			            .nodes = std::vector<project::ParamNode>(copied_->nodes, copied_->nodes + copied_->numNodes)}},
		    static_cast<size_t>(copied_->numNodes) + 2);
	}
	settleCableDepth(*lane);
	return Error::NONE;
}

} // namespace deluge::edits
