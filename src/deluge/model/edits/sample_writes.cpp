#include "model/edits/sample_writes.h"

#include "model/clip/audio_clip.h"
#include "model/edits/edit.h"
#include "model/edits/reversible_edit.h"
#include "model/song/song.h"
#include "project/lane_write_scope.h"
#include "project/version_capture.h"

import std.compat;

namespace deluge::edits {

void record_sample_writes(Action& step, ::Song& song, ::AudioClip& clip, std::string_view name,
                          const std::function<void()>& write) {
	project::VersionCapture frame{song.project};
	{
		const project::DefaultWriteScope scope{project::LaneWrite::Edit};
		write();
		clip.setName(name); // the clip's fields, a pair beside the sample record's
	}
	record_pairs(step, song, frame.take());
}

} // namespace deluge::edits
