/// @file
/// @brief Where a start plays from: the arrangement or the session by the root the UI shows, and the position the UI's
///        PLAY asks for (the arranger's held pad, the restart shortcut, the screen's scroll).
///
/// The arranged song (`support/arranger_rig.h`) shows a bar a column; the arrangement-only instance on its first track
/// sits at bar 8.

#include "definitions_cxx.hpp"
#include "gui/views/automation_root.h"
#include "model/song/song.h"
#include "playback/mode/arrangement.h"
#include "playback/mode/playback_mode.h"
#include "playback/playback_handler.h"
#include "support/arranger_behaviour.h"
#include "support/arranger_rig.h"

#include <cstdint>

#include "ui/shell/profile.h"

#include "cppspec.hpp"
#include "support/spec_main.h"

namespace ab = deluge::ui::test::arranger_behaviour;
namespace ar = deluge::ui::test::arranger;
using ab::Hand;
using deluge::ui::shell::ButtonId;

namespace {

/// @brief A flag as the integer an expectation compares.
[[nodiscard]] int as_int(bool v) {
	return v ? 1 : 0;
}

} // namespace

// clang-format off
describe play_target_spec_body("where a start plays from", $ {

	it("starts from the arrangement's scroll with the restart shortcut held under the arranger's automation view", _ {
		ar::Rig rig;
		ar::ShimSide side{rig};
		side.enter();
		Hand hand{side};
		hand.scroll(2);
		currentSong->persistentView.xScroll[NAVIGATION_CLIP] = 0;
		hand.tap(ButtonId::Clip);
		expect(as_int(automation_on_arranger_view())).to_equal(1, "the automation view over the arrangement");
		hand.press(ButtonId::XEnc);
		hand.tap(ButtonId::Play);
		hand.release(ButtonId::XEnc);
		expect(as_int(currentPlaybackMode == &arrangement)).to_equal(1, "the arrangement plays");
		expect(arrangement.playbackStartedAtPos).to_equal(2 * ar::bar());
		hand.tap(ButtonId::Play);
	});
});
// clang-format on

DELUGE_SPEC(play_target_spec, play_target_spec_body)
