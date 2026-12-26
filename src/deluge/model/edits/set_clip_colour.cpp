#include "model/edits/set_clip_colour.h"

#include "base/error.h"
#include "model/clip/clip.h"
#include "model/edits/edit.h"
#include "model/song/song.h"

namespace deluge::edits {

Error SetClipColour::apply(Context& ctx) {
	Clip* clip = ctx.song.clipForId(clip_.clip_id);
	if (clip == nullptr) {
		return Error::UNSPECIFIED;
	}
	// The colour lives in the clip's record; setColourOffset notes it into the step's frame
	clip->setColourOffset(clip->colourOffset() + offset_);
	return Error::NONE;
}

} // namespace deluge::edits
