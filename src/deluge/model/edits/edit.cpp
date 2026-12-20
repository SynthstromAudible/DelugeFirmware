#include "model/edits/edit.h"
#include "base/error.h"
#include "model/edits/reversible_edit.h"
#include "modulation/automation/record_events.h"
#include "modulation/params/lane_publication.h"
#include "project/lane_write_scope.h"
#include "project/version_capture.h"

namespace deluge::edits {

Error apply(Context& ctx, Edit& edit) {
	deluge::modulation::LaneOperation operation;   // its lanes published for the render once it is whole
	deluge::modulation::commitRecording(ctx.song); // an Edit sees, and lands after, every value recorded
	// Inside a step's frame the step notes what the edit replaces; with none open, the edit is no gesture's step and
	// its records fold into the newest step (fold_into_newest)
	std::optional<project::VersionCapture> frame;
	if (!project::capture_open()) {
		frame.emplace(ctx.model);
	}
	Error error = [&] {
		// Every plain Edit, one EditInStep wraps for an owner's step included, undoes what it writes of the param
		// managers by its own consequences (lane records, inverses), so no frame takes those
		const project::ParamStoresShield own_records{ctx.model};
		const project::LaneWriteScope scope{project::LaneWrite::Edit};
		return edit.apply(ctx);
	}();
	if (frame) {
		project::CapturedVersions captured = frame->take();
		frame.reset();
		fold_into_newest(ctx.song, std::move(captured));
	}
	if (error == Error::NONE) {
		// Snapshot boundary: emit the model-changed event. Per-Edit override (default no-op); apply() still pokes
		// the engine in-line, so the event is a parallel consumer.
		edit.emitEvent(ctx);
	}
	return error;
}

} // namespace deluge::edits
