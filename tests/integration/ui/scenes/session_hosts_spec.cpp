/// @file
/// @brief `SessionScene` on its own shell and through its root view: the grid layout's reach, the same-moment pads it
///        claims, MIDI learn through the root view, a status pad's launch log and a held section pad's repeats editor.

#include "model/clip/clip.h"
#include "model/song/song.h"
#include "ports/session_root.h"
#include "ports/shell_guest_services.h"
#include "support/learn_cable.h"
#include "support/midi_live_group.h"
#include "support/popup_capture.h"
#include "support/preset_card.h"
#include "support/scene_steps.h"
#include "support/session_rig.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <optional>
#include <regex>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "support/session_song.h"
#include "ui/scenes/session/session_scene.h"

#include "cppspec.hpp"
#include "support/spec_main.h"
import deluge.ui.widgets.core.input;
import deluge.ui.shell.profile;

namespace script = deluge::ui::test::scene_steps;
namespace ss = deluge::ui::test::session;
using deluge::ui::shell::ButtonId;
using deluge::ui::widgets::core::EncoderRole;

namespace {

/// @brief A case, the song it plays on and the completeness-ledger row it closes; open until that row's task ports it.
/// @brief A mode the song menu enters before a case's steps.
enum class Mode : uint8_t { None, MenuLearn, MenuLearnGrid, Macros };

/// @brief Builds a case's steps as a parity script writes them.
struct Steps {
	std::vector<script::Step> s;
	Steps& hold(ButtonId b) {
		s.push_back(script::Step::press(b, true));
		return *this;
	}
	Steps& release(ButtonId b) {
		s.push_back(script::Step::press(b, false));
		return *this;
	}
	Steps& pad(uint8_t x, uint8_t y) { return down(x, y).up(x, y); }
	Steps& down(uint8_t x, uint8_t y) {
		s.push_back(script::Step::pad(x, y, true));
		return *this;
	}
	Steps& up(uint8_t x, uint8_t y) {
		s.push_back(script::Step::pad(x, y, false));
		return *this;
	}
	Steps& turn(EncoderRole role, int8_t detents) {
		s.push_back(script::Step::turn(role, detents));
		return *this;
	}
	/// @brief SESSION held while SELECT turns @p detents: the other layout.
	Steps& layout(int8_t detents = 1) {
		return hold(ButtonId::Session).turn(EncoderRole::Select, detents).release(ButtonId::Session);
	}
};

/// @brief The rig every case runs on, the song the case being entered plays on, and whether it plays.
ss::Rig* g_rig = nullptr;
ss::SongKind g_song = ss::SongKind::Boot;
bool g_playing = false;

/// @brief Run on the fresh song before each entry, when a case sets it: the clip flags a transition reads.
void (*g_prepare)() = nullptr;

/// @brief The view's entry for every case: a fresh song of the case's kind, playing if the run plays.
void enter_case_view() {
	g_rig->reseed(g_song);
	if (g_prepare != nullptr) {
		g_prepare();
	}
	if (g_playing) {
		ss::Rig::play();
	}
}

} // namespace

// clang-format off
/// @brief The presets a new track's synth or kit is read from (`card-preset-load.card`'s SYNTHS and KITS), written once.
void write_presets_once() {
	static bool written = false;
	if (!written) {
		deluge::ui::scenes::spec::write_load_presets();
		written = true;
	}
}

/// @brief A way into a clip's view and back: the steps that enter it, and what the case sets up first.
struct Way {
	const char* name;
	void (*prepare)();
	Steps steps;
};
/// @brief Every way into a clip's view and back that Review Focus 4 names, in either layout.
std::vector<Way> back_ways() {
	static Clip* (*const clip0)() = +[] { return currentSong->live.clips.session_clips[0]; };
	return {
    {"rows synth", nullptr, Steps{}.turn(EncoderRole::Vertical, -1).pad(3, 1)},
    {"rows kit", nullptr, Steps{}.turn(EncoderRole::Vertical, -1).pad(3, 4)},
    {"rows midi", nullptr, Steps{}.pad(3, 5)},
    {"rows cv", nullptr, Steps{}.pad(3, 6)},
    {"rows audio", nullptr, Steps{}.pad(3, 7)},
    {"rows keyboard", +[] { static_cast<InstrumentClip*>(clip0())->onKeyboardScreen = true; }, Steps{}.pad(3, 0)},
    {"rows automation", +[] { clip0()->onAutomationClipView = true; }, Steps{}.pad(3, 0)},
    {"grid synth", nullptr, Steps{}.layout().pad(17, 6).turn(EncoderRole::Horizontal, 1).pad(0, 6)},
    {"grid kit", nullptr, Steps{}.layout().pad(17, 6).pad(2, 7)},
    {"grid audio", nullptr, Steps{}.layout().pad(17, 6).pad(5, 7)},
    {"grid keyboard", +[] { static_cast<InstrumentClip*>(clip0())->onKeyboardScreen = true; },
     Steps{}.layout().pad(17, 6).pad(0, 7)},
    {"grid automation", +[] { clip0()->onAutomationClipView = true; }, Steps{}.layout().pad(17, 6).pad(0, 7)},
};
}

/// @brief A way out of the song menu's MIDI learn or macros: what is pressed before and after it.
struct Exit {
	const char* name;
	Mode mode;
	Steps before;
	void (*scene_exit)();
	Steps after;
};
/// @brief The ways out of learn and macros whose grid mode and layout are checked.
std::vector<Exit> mode_exits() {
	return {
    {"learn from the grid's edit mode", Mode::MenuLearnGrid, Steps{}.pad(17, 6),
     +[] { deluge::ui::scenes::session::session_scene().exit_midi_learn(); }, Steps{}.pad(1, 7)},
    {"learn in the rows", Mode::MenuLearn, Steps{}.down(16, 2),
     +[] { deluge::ui::scenes::session::session_scene().exit_midi_learn(); }, Steps{}.up(16, 2).pad(16, 2)},
    {"macros back to the rows", Mode::Macros, Steps{}.pad(16, 3).pad(0, 7),
     +[] { deluge::ui::scenes::session::session_scene().exit_macros_config(); }, Steps{}.pad(3, 7)},
};
}

describe session_hosts("scenes/session SessionScene on its shell and through its root view", $ {
	write_presets_once();

	it("reaches the grid layout when SESSION is held and SELECT turned, on its own shell and through the root view", _ {
		ss::g_settle_loads = false;
		ss::Rig rig;
		g_rig = &rig;
		g_song = ss::SongKind::EightClips;
		deluge::ui::scenes::spec::PopupCapture popups;
		ss::SceneSide scene{enter_case_view, popups};
		ss::AppSide shim{enter_case_view, popups};
		const std::vector<script::Step> to_grid = Steps{}.layout().s;
		for (script::Side* side : {static_cast<script::Side*>(&scene), static_cast<script::Side*>(&shim)}) {
			side->enter();
			uint32_t at = script::kFirstFrameMs;
			for (const script::Step& step : to_grid) {
				side->feed(step, ++at);
			}
			expect(side->frame(at).model).to_contain("layout=1");
		}
		g_rig = nullptr;
	});

	it("claims the rows layout's status and section pads for the same-moment path, and no main pad", _ {
		ss::g_settle_loads = false;
		const auto& scene = deluge::ui::scenes::session::session_scene();
		for (uint8_t y = 0; y < 8; ++y) {
			expect(scene.claims_live_pad(16, y)).to_equal(true);
			expect(scene.claims_live_pad(17, y)).to_equal(true);
			expect(scene.claims_live_pad(0, y)).to_equal(false);
			expect(scene.claims_live_pad(15, y)).to_equal(false);
		}
	});

	it("learns a clip's launch from a note while LEARN and its status pad are held, the note reaching the learn "
	   "through the root view", _ {
		ss::g_settle_loads = false;
		ss::Rig rig;
		g_rig = &rig;
		g_song = ss::SongKind::EightClips;
		deluge::ui::scenes::spec::PopupCapture popups;
		ss::AppSide side{enter_case_view, popups};
		g_playing = false;
		side.enter();
		uint32_t at = script::kFirstFrameMs;
		(void)side.frame(at);
		Clip* const clip = currentSong->live.clips.session_clips[0];
		expect(clip->muteMIDICommand.containsSomething()).to_be_false("nothing learned yet");
		side.feed(script::Step::press(ButtonId::Learn, true), ++at);
		side.feed(script::Step::pad(16, 0, true), ++at);
		(void)side.frame(at += 100);
		expect(deluge::gui::ui::offerMidiLearn(deluge::test::group_of(deluge::ui::test::learn_cable()), deluge::midi::Kind::NoteOn, 1, 60, 100))
		    .to_be_true("the learn took it");
		expect(clip->muteMIDICommand.containsSomething()).to_be_true("the clip's launch learned");
		side.feed(script::Step::pad(16, 0, false), ++at);
		side.feed(script::Step::press(ButtonId::Learn, false), ++at);
		(void)side.frame(at += 100);
		g_rig = nullptr;
	});

	it("logs a status pad's launch while playing and its toggle while stopped", _ {
		ss::g_settle_loads = false;
		ss::Rig rig;
		g_rig = &rig;
		g_song = ss::SongKind::EightClips;
		deluge::ui::scenes::spec::PopupCapture popups;
		ss::AppSide side{enter_case_view, popups};
		g_playing = false;
		side.enter();
		const script::Frame stopped = side.frame(script::kFirstFrameMs);
		side.feed(script::Step::pad(16, 7, true), script::kFirstFrameMs + 1);
		side.feed(script::Step::pad(16, 7, false), script::kFirstFrameMs + 2);
		const script::Frame toggled = side.frame(script::kFirstFrameMs + 2);
		// The pad's row is the eight-clip song's last clip, its audio clip.
		expect(stopped.model).to_contain(" 7aA----/0/0 ");
		expect(toggled.model).to_contain(" 7a-----/0/0 ");
		expect(script::describe_pads(toggled)).not_().to_equal(script::describe_pads(stopped));

		g_playing = true;
		side.enter();
		(void)side.frame(script::kFirstFrameMs);
		side.feed(script::Step::pad(16, 7, true), script::kFirstFrameMs + 1);
		side.feed(script::Step::pad(16, 7, false), script::kFirstFrameMs + 2);
		const script::Frame armed = side.frame(script::kFirstFrameMs + 2);
		expect(armed.model).to_contain(" 7aAo---/0/0 ");
		expect(armed.model).not_().to_contain("queued=0 ");
		g_playing = false;
		g_rig = nullptr;
	});

	it("waits a held section pad into its repeats editor", _ {
		ss::g_settle_loads = false;
		ss::Rig rig;
		g_rig = &rig;
		g_song = ss::SongKind::EightClips;
		g_playing = false;
		deluge::ui::scenes::spec::PopupCapture popups;
		ss::AppSide side{enter_case_view, popups};
		side.enter();
		const script::Frame rest = side.frame(script::kFirstFrameMs);
		side.feed(script::Step::pad(17, 5, true), script::kFirstFrameMs + 1);
		const script::Frame pressed = side.frame(script::kFirstFrameMs + 1);
		const script::Frame held = side.frame(script::kFirstFrameMs + 400);
		expect(pressed.popups).to_equal(rest.popups);
		expect(held.popups).to_equal(std::string{"popup Repeats: infinite\n"});
		g_rig = nullptr;
	});
});
// clang-format on

DELUGE_SPEC(session_hosts_spec, session_hosts)
