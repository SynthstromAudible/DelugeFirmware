#include "model/edits/setting_step.h"

#include "base/error.h"
#include "model/action/action_logger.h"
#include "model/edits/edit.h"
#include "model/edits/reversible_edit.h"
#include "modulation/action/action_type.h"
import std.compat;

namespace deluge::edits {

uint64_t next_setting_run() {
	static uint64_t next = 0;
	return ++next;
}

uint64_t& setting_run_detail::ended() {
	static uint64_t ended = 0;
	return ended;
}

void end_setting_run() {
	++setting_run_detail::ended();
}

StepOpening setting_step(uint64_t run) {
	return StepOpening{.type = ActionType::SETTING_EDIT,
	                   .addition = ActionAddition::ALLOWED,
	                   .join_same_scope_only = true,
	                   .from_menu = true,
	                   .run = RunKey{.key = MergeKey::SETTING_RUN, .scope = run}};
}

Error apply(Context& ctx, Edit& edit, const std::optional<StepOpening>& step) {
	return step ? apply(ctx, edit, *step) : apply(ctx, edit);
}

} // namespace deluge::edits
