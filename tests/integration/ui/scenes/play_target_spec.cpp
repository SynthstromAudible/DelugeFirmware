/// @file
/// @brief Where a start plays from: the arrangement or the session by the root the UI shows, and the position the UI's
///        PLAY asks for (the arranger's held pad, the restart shortcut, the screen's scroll).
///
/// The arranged song (`support/arranger_rig.h`) shows a bar a column; the arrangement-only instance on its first track
/// sits at bar 8.

#include "definitions_cxx.hpp"
#include "gui/ui/shell_host/root_views.h"
#include "gui/ui/shell_host/transport_actions.h"
#include "gui/ui/ui.h"
#include "gui/views/arranger_view.h"
#include "gui/views/automation_root.h"
#include "model/song/song.h"
#include "playback/mode/arrangement.h"
#include "playback/mode/playback_mode.h"
#include "playback/mode/session.h"
#include "playback/playback_handler.h"
#include "project/clip_address.h"
#include "project/play_request.h"
#include "support/arranger_behaviour.h"
#include "support/arranger_rig.h"
#include "support/scene_steps.h"

#include <cstdint>
#include <format>
#include <string>

#include "ui/shell/profile.h"

#include "cppspec.hpp"
#include "support/spec_main.h"

namespace ab = deluge::ui::test::arranger_behaviour;
namespace ar = deluge::ui::test::arranger;
namespace diff = deluge::ui::test::differential;
using ab::Hand;
using deluge::ui::shell::ButtonId;

namespace {

/// @brief A flag as the integer an expectation compares.
[[nodiscard]] int as_int(bool v) {
	return v ? 1 : 0;
}

/// @return @p target in words: what it plays, and which screen's scroll a start from the screen reads.
[[nodiscard]] std::string target_of(deluge::project::PlayTarget target) {
	using deluge::project::PlayFrom;
	const char* const from = target.from == PlayFrom::Arrangement   ? "arrangement"
	                         : target.from == PlayFrom::CurrentClip ? "current clip"
	                                                                : "session";
	return std::format("{}, {} screen", from, target.arrangement_screen ? "arrangement" : "clip");
}

/// @brief The song's count-in, in bars, for a scope; recording off again at its end.
struct CountIn {
	uint8_t saved = playbackHandler.countInBars;
	explicit CountIn(uint8_t bars) { playbackHandler.countInBars = bars; }
	CountIn(const CountIn&) = delete;
	CountIn& operator=(const CountIn&) = delete;
	~CountIn() {
		playbackHandler.countInBars = saved;
		playbackHandler.recording = RecordingMode::OFF;
	}
};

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

	it("sends the arrangement as the play target when the arranger opens, and the session when the song view does", _ {
		ar::Rig rig;
		ar::ShimSide side{rig};
		side.enter();
		expect(target_of(playbackHandler.play_target())).to_equal(std::string{"arrangement, arrangement screen"});
		deluge::gui::shell_host::root_views().to_session();
		deluge::gui::shell_host::dispatchRootViewOpens();
		expect(target_of(playbackHandler.play_target())).to_equal(std::string{"session, clip screen"});
	});

	it("sends the arrangement's screen under the arranger's automation view, and the current clip from a clip entered "
	   "from the arranger", _ {
		ar::Rig rig;
		ar::ShimSide side{rig};
		side.enter();
		Hand hand{side};
		hand.tap(ButtonId::Clip);
		expect(as_int(automation_on_arranger_view())).to_equal(1, "the automation view over the arrangement");
		expect(target_of(playbackHandler.play_target())).to_equal(std::string{"session, arrangement screen"});
		ar::ShimSide::back_to_arranger(arrangerView);
		const deluge::model::InstanceView white = ar::instances(0)[1];
		deluge::gui::shell_host::root_views().into_clip(deluge::project::ClipAddress{.clip_id = white.clip->id()}, 9, 0,
		                                                white.pos);
		deluge::gui::shell_host::dispatchRootViewOpens();
		(void)side.frame(diff::kFirstFrameMs + 400);
		expect(target_of(playbackHandler.play_target())).to_equal(std::string{"current clip, clip screen"});
	});

	it("sends the arrangement's screen under the arranger's automation view after a clip's own automation view", _ {
		ar::Rig rig;
		ar::ShimSide side{rig};
		side.enter();
		Hand hand{side};
		const deluge::model::InstanceView white = ar::instances(0)[1];
		deluge::gui::shell_host::root_views().into_clip(deluge::project::ClipAddress{.clip_id = white.clip->id()}, 9, 0,
		                                                white.pos);
		deluge::gui::shell_host::dispatchRootViewOpens();
		(void)side.frame(diff::kFirstFrameMs + 400);
		hand.tap(ButtonId::Clip);
		expect(as_int(automation_is(getRootUI()))).to_equal(1, "the clip's automation view");
		expect(target_of(playbackHandler.play_target())).to_equal(std::string{"current clip, clip screen"});
		ar::ShimSide::back_to_arranger(arrangerView);
		hand.tap(ButtonId::Clip);
		expect(target_of(playbackHandler.play_target())).to_equal(std::string{"session, arrangement screen"});
	});

	it("plays the arrangement from an external clock's start when the target names it, with no root open", _ {
		ar::Rig rig;
		nullifyUIs();
		playbackHandler.set_play_target({.from = deluge::project::PlayFrom::Arrangement, .arrangement_screen = true});
		playbackHandler.setupPlaybackUsingExternalClock();
		expect(as_int(currentPlaybackMode == &arrangement)).to_equal(1, "the arrangement");
		playbackHandler.endPlayback();
		playbackHandler.set_play_target({});
		playbackHandler.setupPlaybackUsingExternalClock();
		expect(as_int(currentPlaybackMode == &arrangement)).to_equal(0, "the session");
		playbackHandler.endPlayback();
	});

	it("starts at the held arranger pad's position", _ {
		ar::Rig rig;
		ar::ShimSide side{rig};
		side.enter();
		Hand hand{side};
		hand.down(8, 0, ab::kLongMs);
		hand.tap(ButtonId::Play);
		hand.up(8, 0);
		expect(arrangement.playbackStartedAtPos).to_equal(8 * ar::bar());
		hand.tap(ButtonId::Play);
	});

	it("starts from the arranger's scroll with the restart shortcut held, and from the beginning without it", _ {
		ar::Rig rig;
		ar::ShimSide side{rig};
		side.enter();
		Hand hand{side};
		hand.scroll(2);
		hand.press(ButtonId::XEnc);
		hand.tap(ButtonId::Play);
		hand.release(ButtonId::XEnc);
		expect(arrangement.playbackStartedAtPos).to_equal(2 * ar::bar());
		hand.tap(ButtonId::Play);
		hand.tap(ButtonId::Play);
		expect(arrangement.playbackStartedAtPos).to_equal(0);
		hand.tap(ButtonId::Play);
	});

	it("switches a playing session into the arrangement at the held arranger pad's position", _ {
		ar::Rig rig;
		ar::ShimSide side{rig};
		side.enter();
		Hand hand{side};
		deluge::gui::shell_host::root_views().to_session();
		deluge::gui::shell_host::dispatchRootViewOpens();
		playbackHandler.playButtonPressed(kInternalButtonPressLatency);
		expect(as_int(currentPlaybackMode == &::session)).to_equal(1, "the session plays");
		ar::ShimSide::back_to_arranger(arrangerView);
		hand.down(8, 0, ab::kLongMs);
		hand.tap(ButtonId::Play);
		hand.up(8, 0);
		expect(playbackHandler.arrangementPosToStartAtOnSwitch).to_equal(8 * ar::bar());
		expect(as_int(::session.switchToArrangementAtLaunchEvent)).to_equal(1, "the switch is armed");
		playbackHandler.endPlayback();
	});

	it("counts in the arranger's PLAY only while no UI mode is set", _ {
		ar::Rig rig;
		ar::ShimSide side{rig};
		side.enter();
		Hand hand{side};
		const CountIn count_in{1};
		playbackHandler.recording = RecordingMode::NORMAL;
		currentUIMode = UI_MODE_AUDITIONING;
		hand.tap(ButtonId::Play);
		currentUIMode = UI_MODE_NONE;
		expect(as_int(playbackHandler.count_in_active())).to_equal(0, "a UI mode set");
		playbackHandler.endPlayback();
		playbackHandler.recording = RecordingMode::NORMAL;
		hand.tap(ButtonId::Play);
		expect(as_int(playbackHandler.count_in_active())).to_equal(1, "none set");
		playbackHandler.endPlayback();
	});

	it("sends the session when the UIs are torn down between songs", _ {
		ar::Rig rig;
		ar::ShimSide side{rig};
		side.enter();
		nullifyUIs();
		expect(target_of(playbackHandler.play_target())).to_equal(std::string{"session, clip screen"});
	});

	it("starts a clip entered from the arranger in the arrangement, at the instance it was entered at", _ {
		ar::Rig rig;
		ar::ShimSide side{rig};
		side.enter();
		const deluge::model::InstanceView white = ar::instances(0)[1];
		deluge::gui::shell_host::root_views().into_clip(deluge::project::ClipAddress{.clip_id = white.clip->id()}, 9, 0,
		                                                white.pos);
		deluge::gui::shell_host::dispatchRootViewOpens();
		(void)side.frame(diff::kFirstFrameMs + 400);
		playbackHandler.playButtonPressed(kInternalButtonPressLatency);
		expect(as_int(currentPlaybackMode == &arrangement)).to_equal(1, "the arrangement plays");
		expect(arrangement.playbackStartedAtPos).to_equal(white.pos);
		playbackHandler.endPlayback();
	});

	it("starts at the held arranger pad's position from MIDI PLAY and from LOOP", _ {
		ar::Rig rig;
		ar::ShimSide side{rig};
		side.enter();
		Hand hand{side};
		hand.down(8, 0, ab::kLongMs);
		deluge::gui::shell_host::transport_actions().play_by_midi();
		expect(arrangement.playbackStartedAtPos).to_equal(8 * ar::bar());
		playbackHandler.endPlayback();
		deluge::gui::shell_host::transport_actions().loop(false);
		expect(arrangement.playbackStartedAtPos).to_equal(8 * ar::bar());
		playbackHandler.endPlayback();
		playbackHandler.recording = RecordingMode::OFF;
		hand.up(8, 0);
	});
});
// clang-format on

DELUGE_SPEC(play_target_spec, play_target_spec_body)
