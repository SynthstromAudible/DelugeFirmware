/// @file
/// @brief `model::exit_scale_mode`: a clip leaves scale mode with the root note on screen kept on its pad row, the
///        scroll change returned, the clip's rows marked for redrawing.

#include "support/clip_note_rig.h"
#include "support/instrument_clip_rig.h"
#include "support/note_edit_rig.h"

#include "model/clip/instrument_clip.h"
#include "model/clip/scale_mode.h"
#include "model/song/song.h"
#include "music/utils.h"

#include "cppspec.hpp"

#include <optional>

#include "support/spec_main.h"

namespace ne = deluge::ui::test::note_edit;
namespace ic = deluge::ui::test::instrument_clip;

namespace {

/// @brief The lowest pad row showing the song's root note, if any.
[[nodiscard]] std::optional<int32_t> root_row(InstrumentClip& clip) {
	for (int32_t y = 0; y < kDisplayHeight; ++y) {
		if (deluge::music::isSameNote(static_cast<int16_t>(currentSong->project.scale.key.rootNote),
		                              static_cast<int16_t>(clip.getYNoteFromYDisplay(y, currentSong)))) {
			return y;
		}
	}
	return std::nullopt;
}

} // namespace

// clang-format off
describe scale_mode_exit("model/clip exit_scale_mode", $ {
	it("leaves scale mode keeping the root note on its pad row, at every scroll", _ {
		ne::Rig rig{ne::SongKind::SYNTH};
		ic::configure(rig, ic::SongKind::SCALE_ACCIDENTALS, false);
		ic::LegacySide legacy{rig};
		for (int32_t scroll = -6; scroll <= 6; scroll += 3) {
			legacy.enter();
			auto& clip = *static_cast<InstrumentClip*>(currentSong->getCurrentClip());
			expect(clip.inScaleMode).to_equal(true, "the song starts in scale mode");
			clip.yScroll += scroll;
			const std::optional<int32_t> row = root_row(clip);
			expect(row.has_value()).to_equal(true, "a root note on screen");
			const int32_t pitch = clip.getYNoteFromYDisplay(*row, currentSong);
			const int32_t scroll_before = clip.yScroll;
			const int32_t adjust = deluge::model::exit_scale_mode(clip, *currentSong);
			expect(clip.inScaleMode).to_equal(false);
			expect(clip.yScroll - scroll_before).to_equal(adjust, "the change returned");
			expect(clip.getYNoteFromYDisplay(*row, currentSong)).to_equal(pitch, "the root keeps its row");
		}
	});
});
// clang-format on

DELUGE_SPEC(scale_mode_exit_spec, scale_mode_exit)
