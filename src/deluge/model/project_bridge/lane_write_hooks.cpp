#include "model/project_bridge/lane_write_hooks.h"

#include "memory/heaps.h"
#include "model/action/action_logger.h"
#include "project/lane_write_scope.h"

namespace deluge::bridge {

void install_lane_write_hooks() {
	project::set_render_tier_query([] { return memory::onRenderTier(); });
	project::set_unrecorded_write_hook([] { actionLogger.note_record_failed(); });
}

} // namespace deluge::bridge
