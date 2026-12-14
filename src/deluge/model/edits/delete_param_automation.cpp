#include "model/edits/delete_param_automation.h"

#include "model/action/action_logger.h"
#include "model/edits/edit_cable.h"
#include "model/project_bridge/lane_target.h"
#include "modulation/automation/lane_ops.h"

namespace deluge::edits {

std::expected<Inverse, Error> DeleteLaneAutomation::apply(Context& ctx) {
	project::ParamAddress address = address_;
	const std::optional<bridge::LaneTarget> lane = lane_for(ctx.song, address, resolve_);
	if (!lane) {
		return std::unexpected(Error::UNSPECIFIED);
	}
	std::optional<project::LaneRecord> record = automation::delete_automation_recorded(*lane);
	std::vector<LaneEntry> entries;
	if (record) {
		entries.push_back({.address = address, .record = std::move(*record)});
	}
	return make_inverse<LaneRecords>(RecordedLanes{std::move(entries), LaneDirection::Undo});
}

Error DeleteParamAutomation::apply(Context& ctx) {
	DeleteLaneAutomation edit{address_, resolve_};
	const Error error =
	    edits::apply(ctx, edit, StepOpening{.type = ActionType::AUTOMATION_DELETE, .addition = addition_});
	if (error != Error::NONE) {
		return error;
	}
	// A cable left with nothing goes once the step holds the clear: undo puts the cable back before the clear's lane
	// records replay onto its lane, and redo takes it after
	project::ParamAddress address = address_;
	if (const std::optional<bridge::LaneTarget> lane = lane_for(ctx.song, address, resolve_)) {
		settleCableDepth(*lane);
	}
	return Error::NONE;
}

} // namespace deluge::edits
