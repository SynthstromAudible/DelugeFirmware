#include "model/edits/shift_clip.h"

#include "model/clip/clip.h"
#include "model/model_stack.h"
#include "model/song/song.h"

namespace deluge::edits {

std::expected<Inverse, Error> ShiftClip::apply(Context& ctx) {
	::Clip* clip = ctx.song.clipForId(clip_.clip_id);
	if (clip == nullptr) {
		return std::unexpected(Error::BUG);
	}
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	ModelStackWithTimelineCounter* stack = setupModelStackWithTimelineCounter(memory, &ctx.song, clip);
	shifted_ = clip->shiftHorizontally(stack, shiftAmount_, shiftAutomation_, shiftSequenceAndMPE_);
	if (!shifted_) {
		return std::unexpected(Error::UNSPECIFIED); // nothing moved: no step
	}
	if (shiftAutomation_) {
		clip->forgetTimedMainKeys(); // main's lanes did not move with the clip's
	}
	return make_inverse<ShiftClip>(clip_, -shiftAmount_, shiftAutomation_, shiftSequenceAndMPE_);
}

bool ShiftClip::absorb(ReversibleEdit& newer) {
	shiftAmount_ += static_cast<ShiftClip&>(newer).shiftAmount_;
	return true;
}

} // namespace deluge::edits
