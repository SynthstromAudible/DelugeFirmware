/// @file
/// @brief Engine messages read off the engine that raises them: the code goes into the notice queue, and the UI says
///        it. `message_text_spec` holds every code's words; these hold that the engine's own call raises the code.

#include "model/clip/clip.h"
#include "model/song/song.h"
#include "playback/playback_handler.h"
#include "support/popup_capture.h"
#include "support/session_rig.h"

#include <string>

#include "support/session_song.h"

#include "cppspec.hpp"
#include "support/spec_main.h"

namespace ss = deluge::ui::test::session;
using deluge::ui::scenes::spec::PopupCapture;

// clang-format off
describe engine_message_sources("engine calls that raise a message", $ {
	it("says it can't grab the tempo from a clip that is not a recording audio clip", _ {
		ss::Rig rig{ss::SongKind::EightClips};
		Clip* const clip = currentSong->live.clips.session_clips[0];
		PopupCapture popups;
		playbackHandler.grabTempoFromClip(clip);
		expect(popups.seen_text()).to_equal(std::string{"popup: Can't grab tempo from clip\n"});
	});
});
// clang-format on

DELUGE_SPEC(engine_message_sources_spec, engine_message_sources)
