#include "model/edits/set_clip_section.h"

#include "base/error.h"
#include "model/clip/clip.h"
#include "model/edits/edit.h"
#include "model/edits/reversible_edit.h"
#include "model/edits/row_notes.h"
#include "model/song/song.h"
#include "project/topology/ids.h"
#include <cstdint>
#include <expected>

namespace deluge::edits {

std::expected<Inverse, Error> SetClipSection::apply(Context& ctx) {
	::Clip* clip = ctx.song.clipForId(clip_.clip_id);
	if (clip == nullptr) {
		return std::unexpected(Error::BUG);
	}
	const uint8_t before = clip->section();
	clip->setSection(section_);
	return make_inverse<SetClipSection>(clip_, before);
}

uint64_t SetClipSection::merge_scope() const noexcept {
	return clip_scope(project::ClipId{clip_.clip_id});
}

} // namespace deluge::edits
