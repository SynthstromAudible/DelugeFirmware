/// @file
/// @brief The session scene's rows layout played by gestures on a real song: what a status or section pad launches,
///        what a held clip's pad, buttons and encoders do to the song, the layout switch and the scroll's bounds.
///
/// The eight-clip song's rows 0 to 7 are session clips 0 to 7 (the rows are scrolled to show all eight): clips 0 and 1
/// are one synth's, 2 another's, 3 and 4 one kit's, 5 a MIDI clip, 6 a CV clip and 7 an audio clip, in sections 0, 1,
/// 2, 0, 1, 1, 2, 0. The expected values follow the rules the legacy session view runs
/// (`origin/main:src/deluge/gui/views/ session_view.cpp`, `Session::armSection` and
/// `Session::userWantsToArmClipsToStartOrSolo` in `origin/main:src/deluge/playback/mode/session.cpp`).

#include "support/session_behaviour.h"

#include <cstdint>
#include <string>
#include <vector>

#include "base/notify/dirty_set.h"
#include "definitions_cxx.hpp"
#include "memory/heaps.h"
#include "model/song/song.h"
#include "playback/mode/session.h"
#include "playback/playback_handler.h"
#include "playback/render_requests.h"
#include "support/session_song.h"

#include "cppspec.hpp"
#include "support/spec_main.h"
import deluge.ui.widgets.core.input;
import deluge.ui.shell.profile;

namespace sb = deluge::ui::test::session_behaviour;
namespace ss = deluge::ui::test::session;
using deluge::ui::shell::ButtonId;
using deluge::ui::widgets::core::EncoderRole;
using sb::Play;

// clang-format off
describe session_status_pads("scenes/session the status pads launch, solo and arm", $ {
	it("toggles a clip's launch from its status pad, and a second tap puts it back", _ {
		Play p;
		const bool before = p.active(7);
		p.pad(16, 7);
		expect(p.active(7)).to_equal(!before);
		expect(p.armed(7)).to_be_false();
		expect(p.active(6)).to_equal(true);
		p.pad(16, 7);
		expect(p.active(7)).to_equal(before);
	});

	it("arms a launch for the next boundary while the song plays, leaving the clip as it is until then", _ {
		Play p{ss::SongKind::EightClips, true};
		const bool before = p.active(7);
		p.pad(16, 7);
		expect(p.active(7)).to_equal(before);
		expect(p.armed(7)).to_be_true();
		expect(p.queued()).to_be_true();
	});

	it("launches at once on a status pad pressed with SHIFT, even while the song plays", _ {
		Play p{ss::SongKind::EightClips, true};
		const bool before = p.active(5);
		p.hold(ButtonId::Shift).pad(16, 5).release(ButtonId::Shift);
		expect(p.active(5)).to_equal(!before);
		expect(p.armed(5)).to_be_false();
	});

	it("solos a clip from its status pad with X held, and a second press unsolos it", _ {
		Play p;
		p.hold(ButtonId::XEnc).pad(16, 4);
		expect(p.soloing(4)).to_be_true();
		expect(p.soloing(3)).to_be_false();
		p.pad(16, 4);
		expect(p.soloing(4)).to_be_false();
		p.release(ButtonId::XEnc);
		expect(p.idle()).to_be_true();
	});

	it("arms a clip for recording from its status pad with RECORD held, and a second press disarms it", _ {
		Play p;
		const bool before = p.armed_to_record(3);
		p.hold(ButtonId::Record).pad(16, 3);
		expect(p.armed_to_record(3)).to_equal(!before);
		p.pad(16, 3);
		expect(p.armed_to_record(3)).to_equal(before);
		p.release(ButtonId::Record);
	});

	it("does not launch a clip whose status pad is pressed under an empty row", _ {
		Play p{ss::SongKind::Boot};
		const std::string before = p.digest();
		p.pad(16, 0);
		expect(p.digest()).to_equal(before);
	});

	it("opens the clip's settings from SELECT while its status pad is held, and leaves the launch the press made", _ {
		Play p;
		p.down(16, 6);
		const bool launched = p.active(6);
		p.tap(ButtonId::SelectEnc);
		expect(p.ui_over_session()).to_be_true();
		expect(p.active(6)).to_equal(launched);
	});
});

describe session_section_pads("scenes/session the section pads launch sections and set their repeats", $ {
	it("launches a section from its pad on a stopped song: its clips play and every other section's stop", _ {
		Play p;
		p.pad(17, 6); // clip 6's section (2)
		for (int32_t i = 0; i < p.clips(); ++i) {
			expect(p.active(i)).to_equal(p.section(i) == 2);
		}
	});

	it("arms the section for the next boundary while the song plays: every clip of another section is armed to stop", _ {
		Play p{ss::SongKind::EightClips, true};
		std::vector<bool> was;
		for (int32_t i = 0; i < p.clips(); ++i) {
			was.push_back(p.active(i));
		}
		p.pad(17, 6);
		// A clip is armed when launching the section would change it: a clip outside it that plays stops, one inside
		// it that does not play starts.
		for (int32_t i = 0; i < p.clips(); ++i) {
			expect(p.armed(i)).to_equal(was[i] != (p.section(i) == 2));
		}
		expect(p.queued()).to_be_true();
	});

	it("moves a clip to the next free section from its section pad with SHIFT, one undo step", _ {
		Play p;
		const int32_t was = p.section(7);
		const int32_t depth = p.undo_depth();
		p.hold(ButtonId::Shift).pad(17, 7).release(ButtonId::Shift);
		expect(p.section(7)).not_().to_equal(was);
		expect(p.undo_depth()).to_equal(depth + 1);
		expect(p.undo()).to_be_true();
		expect(p.section(7)).to_equal(was);
		expect(p.redo()).to_be_true();
		expect(p.section(7)).not_().to_equal(was);
	});

	it("waits a held section pad into its repeats editor, and its release launches nothing", _ {
		Play p;
		const std::string before = p.digest();
		p.down_for(17, 5, 400);
		expect(p.popups()).to_contain("Repeats: infinite");
		p.up(17, 5);
		expect(p.digest()).to_equal(before);
		expect(p.idle()).to_be_true();
	});

	it("turns the repeats up and down within -2 and the upper bound, SELECT press resetting them to infinite", _ {
		Play p;
		p.down_for(17, 5, 400);
		const int32_t section = p.section(5);
		p.turn(EncoderRole::Select, 2);
		expect(p.repeats(section)).to_equal(2);
		p.turn(EncoderRole::Select, -5);
		expect(p.repeats(section)).to_equal(-2);
		p.turn(EncoderRole::Select, 1);
		p.tap(ButtonId::SelectEnc);
		expect(p.repeats(section)).to_equal(0);
		p.up(17, 5);
	});

	it("starts editing a section's repeats from the first SELECT turn of a short hold, without changing them", _ {
		Play p;
		p.down(17, 5);
		p.turn(EncoderRole::Select, 1);
		expect(p.repeats(p.section(5))).to_equal(0);
		p.turn(EncoderRole::Select, 1);
		expect(p.repeats(p.section(5))).to_equal(1);
		p.up(17, 5);
	});

	it("arms a clip's section from the section pad pressed while the clip is held, once, at the clip's release", _ {
		Play p{ss::SongKind::EightClips, true};
		std::vector<bool> was;
		for (int32_t i = 0; i < p.clips(); ++i) {
			was.push_back(p.active(i));
		}
		p.down(0, 6).pad(17, 6);
		for (int32_t i = 0; i < p.clips(); ++i) {
			expect(p.armed(i)).to_equal(was[i] != (p.section(i) == 2));
		}
		p.up(0, 6);
		expect(p.idle()).to_be_true();
	});

	it("cancels a queued launch from SELECT, arming nothing", _ {
		Play p{ss::SongKind::EightClips, true};
		p.pad(16, 7);
		expect(p.queued()).to_be_true();
		p.tap(ButtonId::SelectEnc);
		expect(p.queued()).to_be_false();
		for (int32_t i = 0; i < p.clips(); ++i) {
			expect(p.armed(i)).to_be_false();
		}
		expect(p.ui_over_session()).to_be_false();
	});
});
/// @brief Nothing to sync a launch to but the clips: no MIDI clock out and no metronome (the host's settings send the
///        clock), as when the launch tick finds nothing to sync to. Put back at the scope's end.
struct NoClockToSyncTo {
	bool clock_out = playbackHandler.midiOutClockEnabled;
	bool metronome = playbackHandler.metronomeOn;
	NoClockToSyncTo() {
		playbackHandler.midiOutClockEnabled = false;
		playbackHandler.metronomeOn = false;
	}
	NoClockToSyncTo(const NoClockToSyncTo&) = delete;
	NoClockToSyncTo& operator=(const NoClockToSyncTo&) = delete;
	~NoClockToSyncTo() {
		playbackHandler.midiOutClockEnabled = clock_out;
		playbackHandler.metronomeOn = metronome;
	}
};

describe session_section_restart("scenes/session the launch tick's section restart, asked of the interaction tier", $ {
	it("restarts playback on the section when nothing plays to sync to by the time the request runs", _ {
		Play p{ss::SongKind::EightClips, true};
		const NoClockToSyncTo no_clock;
		for (int32_t i = 0; i < p.clips(); ++i) {
			p.clip(i)->activeIfNoSolo = false;
		}
		deluge::playback::sectionRestartWantedRendered(2, 1);
		deluge::playback::applyRenderRequests();
		std::vector<bool> plays;
		for (int32_t i = 0; i < p.clips(); ++i) {
			plays.push_back(p.active(i));
		}
		std::vector<bool> section2;
		for (int32_t i = 0; i < p.clips(); ++i) {
			section2.push_back(p.section(i) == 2);
		}
		expect(plays).to_equal(section2);
		expect(playbackHandler.isInternalClockActive()).to_be_true();
	});

	it("arms the section instead when clips play by then, so they are not cut off", _ {
		Play p{ss::SongKind::EightClips, true};
		std::vector<bool> was;
		for (int32_t i = 0; i < p.clips(); ++i) {
			was.push_back(p.active(i));
		}
		deluge::playback::sectionRestartWantedRendered(2, 1);
		deluge::playback::applyRenderRequests();
		std::vector<bool> now;
		for (int32_t i = 0; i < p.clips(); ++i) {
			now.push_back(p.active(i));
		}
		expect(now).to_equal(was);
		expect(p.queued()).to_be_true();
	});

	it("does nothing once the song stopped before the request ran", _ {
		Play p{ss::SongKind::EightClips, true};
		std::vector<bool> was;
		for (int32_t i = 0; i < p.clips(); ++i) {
			was.push_back(p.active(i));
		}
		playbackHandler.endPlayback();
		deluge::playback::sectionRestartWantedRendered(2, 1);
		deluge::playback::applyRenderRequests();
		std::vector<bool> now;
		for (int32_t i = 0; i < p.clips(); ++i) {
			now.push_back(p.active(i));
		}
		expect(now).to_equal(was);
		expect(playbackHandler.isEitherClockActive()).to_be_false();
	});

	it("does nothing for a request the render made for another song", _ {
		Play p{ss::SongKind::EightClips, true};
		const NoClockToSyncTo no_clock;
		for (int32_t i = 0; i < p.clips(); ++i) {
			p.clip(i)->activeIfNoSolo = false;
		}
		Song* const current = currentSong;
		currentSong = nullptr; // the request names the song current when it was made
		deluge::playback::sectionRestartWantedRendered(2, 1);
		currentSong = current;
		deluge::playback::applyRenderRequests();
		std::vector<bool> now;
		for (int32_t i = 0; i < p.clips(); ++i) {
			now.push_back(p.active(i));
		}
		expect(now).to_equal(std::vector<bool>(now.size(), false));
	});
});

describe session_launch_follow_feedback("scenes/session a launch asks for MIDI follow's feedback", $ {
	it("raises the feedback fact when a launched clip becomes its output's active one", _ {
		Play p{ss::SongKind::EightClips, true};
		Clip* launched = nullptr;
		for (int32_t i = 0; i < p.clips() && launched == nullptr; ++i) {
			if (!p.active(i) && p.clip(i)->output->getActiveClip() != p.clip(i)) {
				launched = p.clip(i);
			}
		}
		expect(launched).not_().to_be_null();
		::session.armClipLowLevel(launched, ArmState::ON_NORMAL);
		(void)deluge::base::notify::dirty().drain();
		{
			const deluge::memory::RenderBlock block; // a launch runs on the render
			::session.doLaunch(false);
		}
		const deluge::base::notify::DirtySet raised = deluge::base::notify::dirty().drain();
		expect(raised.has(deluge::base::notify::Dirty::FollowFeedback)).to_be_true();
		expect(launched->output->getActiveClip()).to_equal(launched);
	});
});
// clang-format on

DELUGE_SPEC(session_behaviour_spec, session_status_pads, session_section_pads, session_section_restart,
            session_launch_follow_feedback)
