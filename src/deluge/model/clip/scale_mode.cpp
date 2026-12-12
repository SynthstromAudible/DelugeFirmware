/// @file
/// @brief Taking an instrument clip out of scale mode.

#include "model/clip/scale_mode.h"

#include "board_layout.hpp"
#include "model/clip/instrument_clip.h"
#include "model/song/song.h"
#include "music/utils.h"
#include "util/notify.h"

namespace deluge::model {

int32_t exit_scale_mode(InstrumentClip& clip, Song& song) {
	// The pitch at the row the exit keeps still: the lowest root note on screen, else the bottom row's.
	int32_t adjust = clip.getYNoteFromYVisual(clip.yScroll + 1, &song) - 1 - clip.yScroll;
	for (int32_t y = 0; y < kDisplayHeight; ++y) {
		const int32_t pitch = clip.getYNoteFromYDisplay(y, &song);
		if (deluge::music::isSameNote(static_cast<int16_t>(song.project.scale.key.rootNote),
		                              static_cast<int16_t>(pitch))) {
			adjust = pitch - y - clip.yScroll;
			break;
		}
	}
	clip.inScaleMode = false;
	clip.deleteOldDrumNames();
	clip.yScroll += adjust;
	deluge::base::notify::raise(deluge::base::notify::Dirty::RowColours);
	return adjust;
}

} // namespace deluge::model
