#include "model/edits/set_patch_cable.h"

#include "base/error.h"
#include "model/edits/cable_model.h"
#include "model/edits/edit.h"
#include "model/edits/set_param_value.h"
#include "model/model_stack.h"
#include "model/project_bridge/lane_target.h"
#include "model/project_bridge/param_stack.h"
#include "model/snapshot/param_snapshot.h"
#include "modulation/automation/auto_param.h"
#include "modulation/automation/lane_command.h"
#include "modulation/automation/lane_ops.h"
#include "modulation/automation/record_events.h"
#include "modulation/patch/patch_cable.h"
#include "processing/players/playing_value.h"
#include "project/baselines.h"
#include "project/param_address.h"
#include "project/param_automation.h"
#include "project/song.h"
#include <cstdint>
#include <optional>

namespace deluge::edits {

Error SetPatchCable::apply(Context& ctx) {
	const std::optional<deluge::bridge::LaneTarget> lane = deluge::bridge::cable_lane_at(ctx.song, cable_, polarity_);
	if (!lane) {
		// A cable the sound lacks, with no slot left for it: #5425's "too many patch cables"
		const project::ParamAddress sound{cable_.owner, project::ParamSpace::ENGINE, {}, cable_.clip_id};
		return cables::list_at(ctx.song, sound).size() >= project::kMaxRoutesPerSet ? Error::TooManyPatchCables
		                                                                            : Error::UNSPECIFIED;
	}
	if (write_ == Write::SETUP) {
		// The value alone, into the record and the engine's cursor: no undo step, no automation.
		const int32_t oldValue = deluge::players::shownValue(*lane);
		if (ctx.model.resolveParam(cable_) != nullptr) {
			deluge::snapshot::ParamSnapshot::applyPatch(ctx.model, cable_, value_, 0, 0, std::nullopt);
			deluge::automation::project_scalar_from_store(*lane, oldValue, /*isPlaying=*/false);
		}
		else {
			deluge::project::set_base(*deluge::bridge::doc_of(*lane), deluge::bridge::frame_of(*lane).baseline, value_);
		}
		deluge::modulation::postLaneCommand(*lane,
		                                    {.kind = deluge::modulation::LaneCommand::Kind::BASE, .value = value_}, 0);
		return Error::NONE;
	}
	// The strength write binds the sound's cable set to the record where it is not yet, which copies the new cable, its
	// polarity with it.
	SetParamValue write{cable_, value_};
	return deluge::edits::apply(ctx, write);
}

} // namespace deluge::edits
