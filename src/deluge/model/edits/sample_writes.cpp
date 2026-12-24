#include "model/edits/sample_writes.h"

#include "base/error.h"
#include "model/action/action_logger.h"
#include "model/clip/audio_clip.h"
#include "model/edits/clip_edits.h"
#include "model/edits/edit.h"
#include "model/edits/reversible_edit.h"
#include "model/song/song.h"
#include "project/lane_write_scope.h"
#include "project/topology/ids.h"
#include "project/version_capture.h"

import std.compat;

namespace deluge::edits {

void record_sample_writes(Action& step, ::Song& song, ::AudioClip& clip, std::string_view name,
                          const std::function<void()>& write) {
	project::VersionCapture frame{song.project};
	{
		const project::DefaultWriteScope scope{project::LaneWrite::Edit};
		write();
	}
	record_pairs(step, song, frame.take());
	if (clip.name == name) {
		return;
	}
	Context ctx{song, song.project};
	SetClipName rename{project::ClipId{clip.id()}, std::string{name}};
	std::expected<Inverse, Error> inverse = rename.apply(ctx);
	if (inverse) {
		record_inverse(step, std::move(*inverse));
	}
	else {
		actionLogger.note_record_failed();
	}
}

} // namespace deluge::edits
