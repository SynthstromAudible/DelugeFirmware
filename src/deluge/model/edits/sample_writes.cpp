#include "model/edits/sample_writes.h"

#include "model/clip/audio_clip.h"
#include "model/edits/edit.h"
#include "model/edits/recording.h"
#include "model/edits/reversible_edit.h"
#include "model/song/song.h"
#include "project/lane_write_scope.h"

import std.compat;
import deluge.project.transaction;

namespace deluge::edits {

void record_sample_writes(Action& step, ::Song& song, ::AudioClip& clip, std::string_view name,
                          const std::function<void()>& write) {
	project::Transaction transaction{song.project};
	{
		const RecordInto recording = RecordInto::nested(transaction);
		const project::DefaultWriteScope scope{project::LaneWrite::Edit};
		write();
		clip.setName(name); // the clip's fields, a pair beside the sample record's
	}
	record_pairs(step, song, transaction.take());
}

} // namespace deluge::edits
