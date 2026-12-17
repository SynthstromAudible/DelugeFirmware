#include "model/edits/set_clip_launch_style.h"

#include "base/error.h"
#include "definitions_cxx.hpp"
#include "model/clip/clip.h"
#include "model/edits/edit.h"
#include "model/edits/reversible_edit.h"
#include "model/edits/row_notes.h"
#include "model/song/song.h"
#include "project/topology/ids.h"
#include <cstdint>
#include <expected>

namespace deluge::edits {

std::expected<Inverse, Error> SetClipLaunchStyle::apply(Context& ctx) {
	::Clip* clip = ctx.song.clipForId(clip_.clip_id);
	if (clip == nullptr) {
		return std::unexpected(Error::BUG);
	}
	const LaunchStyle before = clip->launchStyle();
	clip->setLaunchStyle(style_);
	return make_inverse<SetClipLaunchStyle>(clip_, before);
}

uint64_t SetClipLaunchStyle::merge_scope() const noexcept {
	return clip_scope(project::ClipId{clip_.clip_id});
}

} // namespace deluge::edits
