#include "model/edits/edit.h"
#include "base/error.h"
#include "modulation/automation/record_events.h"
#include "modulation/params/lane_publication.h"
#include "project/lane_write_scope.h"

namespace deluge::edits {

Error apply(Context& ctx, Edit& edit) {
	deluge::modulation::LaneOperation operation;   // its lanes published for the render once it is whole
	deluge::modulation::commitRecording(ctx.song); // an Edit sees, and lands after, every value recorded
	Error error = [&] {
		// These Edits record into the step they open themselves (ActionLogger::getNewAction)
		const project::LaneWriteScope scope{project::LaneWrite::Edit};
		return edit.apply(ctx);
	}();
	if (error == Error::NONE) {
		// Snapshot boundary: emit the model-changed event. Per-Edit override (default no-op); apply() still pokes
		// the engine in-line, so the event is a parallel consumer.
		edit.emitEvent(ctx);
	}
	return error;
}

} // namespace deluge::edits
