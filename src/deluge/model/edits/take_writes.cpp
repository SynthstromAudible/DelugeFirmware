#include "model/edits/take_writes.h"

#include "base/function_ref.h"
#include "model/edits/reversible_edit.h"
#include "model/song/song.h"
#include "project/capture_stores.h"
#include "project/lane_write_scope.h"
#include "project/version_capture.h"

import std.compat;

namespace deluge::edits {

void record_take_writes(::Song& song, Action* step, base::function_ref<void()> write) {
	if (step == nullptr) {
		const project::LaneWriteScope scope{project::LaneWrite::Runtime};
		write();
		return;
	}
	project::VersionCapture frame{song.project};
	{
		const project::LaneWriteScope scope{project::LaneWrite::Edit};
		write();
	}
	project::CapturedVersions captured = frame.take();
	// A row the take made or dropped is no step's: undo keeps a row a take made
	std::erase_if(captured.template of<project::NoteRowRecords>(),
	              [](const auto& pair) { return !pair.before || !pair.after; });
	record_pairs(*step, song, std::move(captured), std::nullopt, FoldRule::Continues);
}

} // namespace deluge::edits
