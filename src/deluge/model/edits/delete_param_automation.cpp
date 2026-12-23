#include "model/edits/delete_param_automation.h"

#include "base/error.h"
#include "model/action/action_logger.h"
#include "model/edits/edit.h"
#include "model/edits/edit_cable.h"
#include "model/edits/lane_records.h"
#include "model/edits/owner_lanes.h"
#include "model/edits/reversible_edit.h"
#include "model/edits/set_param_value.h"
#include "model/project_bridge/lane_target.h"
#include "modulation/action/action_type.h"
#include "modulation/automation/lane_ops.h"
#include "project/param_address.h"
#include "project/version_capture.h"
import std;

namespace deluge::edits {

std::expected<Inverse, Error> DeleteLaneAutomation::apply(Context& ctx) {
	project::ParamAddress address = address_;
	const std::optional<bridge::LaneTarget> lane = lane_for(ctx.song, address, resolve_);
	if (!lane) {
		return std::unexpected(Error::UNSPECIFIED);
	}
	const project::ParamStoresShield sets{ctx.model}; // the step holds the lane, not its set
	if (const project::DocAutoParam* doc = lane_at(ctx.song, address)) {
		note_lane(ctx, address, *doc);
	}
	(void)automation::delete_automation_changed(*lane);
	return Inverse{}; // the lane is all it changes: the step's lane record holds it
}

Error DeleteParamAutomation::apply(Context& ctx) {
	DeleteLaneAutomation edit{address_, resolve_};
	const Error error =
	    edits::apply(ctx, edit, StepOpening{.type = ActionType::AUTOMATION_DELETE, .addition = addition_});
	if (error != Error::NONE) {
		return error;
	}
	// A cable left with nothing goes once the step holds the clear: undo puts the cable back before the step's lane
	// record restores its lane, and redo takes it after
	project::ParamAddress address = address_;
	if (const std::optional<bridge::LaneTarget> lane = lane_for(ctx.song, address, resolve_)) {
		settleCableDepth(*lane);
	}
	return Error::NONE;
}

} // namespace deluge::edits
