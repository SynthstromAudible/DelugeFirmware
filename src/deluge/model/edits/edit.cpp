#include "model/edits/edit.h"
#include "base/error.h"
#include "model/edits/recording.h"
#include "model/edits/reversible_edit.h"
#include "modulation/automation/record_events.h"
#include "modulation/params/lane_publication.h"
#include "project/lane_write_scope.h"

import std.compat;
import deluge.project.transaction;

namespace deluge::edits {

Error apply(Context& ctx, Edit& edit) {
	deluge::modulation::LaneOperation operation;   // its lanes published for the render once it is whole
	deluge::modulation::commitRecording(ctx.song); // an Edit sees, and lands after, every value recorded
	// Inside a step's transaction the step notes what the edit replaces; with none open, the edit is no gesture's step
	// and its records fold into the newest step (fold_into_newest)
	std::optional<project::Transaction> own;
	std::optional<RecordInto> recording;
	if (!recording_open()) {
		own.emplace(ctx.model);
		recording.emplace(*own);
	}
	Error error = [&] {
		// Every plain Edit, one EditInStep wraps for an owner's step included, undoes what it writes of the param
		// managers by its own consequences (lane records, inverses), so no transaction takes those
		const ParamStoresShield own_records{ctx.model};
		const project::LaneWriteScope scope{project::LaneWrite::Edit};
		const InTransaction in{ctx, recording_past_shields()};
		return edit.apply(ctx);
	}();
	recording.reset();
	if (own) {
		fold_into_newest(ctx.song, own->take());
	}
	if (error == Error::NONE) {
		// Snapshot boundary: emit the model-changed event. Per-Edit override (default no-op); apply() still pokes
		// the engine in-line, so the event is a parallel consumer.
		edit.emitEvent(ctx);
	}
	return error;
}

} // namespace deluge::edits
