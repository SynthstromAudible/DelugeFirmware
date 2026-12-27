/// @file
/// @brief The host's `LaunchActions`: each call leaves the launch log the session view's press it stands for leaves, on
///        the eight-clip song, stopped and playing; its track members mute, solo and arm the arrangement's tracks.

#include "board_layout.hpp"
#include "gui/ui/root_ui.h"
#include "gui/ui/shell_root_view.h"
#include "hid/button.h"
#include "project/clip_address.h"
#include "support/arranger_rig.h"
#include "support/popup_capture.h"
#include "support/scene_steps.h"
#include "support/session_rig.h"

#include "gui/views/session_root.h"
#include "hid/matrix/matrix_driver.h"
#include "model/clip/clip.h"
#include "model/song/song.h"
#include "ports/launch_actions.h"
#include "support/session_song.h"
#include "ui/scenes/bind/ports/launch_actions.h"

#include <cstdint>
#include <filesystem>
#include <format>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "ui/scenes/root_kinds.h"
#include "ui/shell/profile.h"
#include "ui/widgets/core/input.h"

#include "board_layout.hpp"
#include "project/arrangement.h"
#include "project/clip_address.h"
#include <cstdint>
#include <string_view>

#include "cppspec.hpp"
#include "support/spec_main.h"

namespace diff = deluge::ui::test::differential;
namespace ss = deluge::ui::test::session;
namespace ar = deluge::ui::test::arranger;
using deluge::project::ClipAddress;
using deluge::ui::shell::ButtonId;

namespace {

ss::Rig* g_rig = nullptr;
bool g_playing = false;

void enter_eight_clips() {
	g_rig->reseed(ss::SongKind::EightClips);
	if (g_playing) {
		ss::Rig::play();
	}
}

/// @brief The session clip at @p index of the song now current.
ClipAddress clip_at(int32_t index) {
	return ClipAddress{.clip_id = currentSong->live.clips.session_clips[index]->id()};
}

/// @brief One legacy press and the port call that stands for it.
struct Pair {
	std::string name;
	std::vector<diff::Step> legacy;
	std::function<void(deluge::ui::scenes::bind::LaunchActions&)> port;
	bool acts_stopped = true; ///< legacy's press changes the song or the log with the song stopped
	bool acts_playing = true; ///< and with it playing
};

std::vector<Pair> pairs() {
	using diff::Step;
	auto& p = Step::pad;
	return {
	    {"tap", {p(16, 7, true), p(16, 7, false)}, [](auto& a) { a.toggle(clip_at(7), false); }},
	    {"shift_tap",
		 {Step::press(ButtonId::Shift, true), p(16, 5, true), p(16, 5, false), Step::press(ButtonId::Shift, false)},
		 [](auto& a) { a.toggle(clip_at(5), true); }},
	    {"solo",
		 {Step::press(ButtonId::XEnc, true), p(16, 4, true), p(16, 4, false), Step::press(ButtonId::XEnc, false)},
		 [](auto& a) { a.solo(clip_at(4), false); }},
	    {"section", {p(17, 6, true), p(17, 6, false)}, [](auto& a) { a.arm_section(2); }},
	    {"section_cycle",
		 {Step::press(ButtonId::Shift, true), p(17, 0, true), p(17, 0, false), Step::press(ButtonId::Shift, false)},
		 [](auto& a) { a.cycle_clip_section(clip_at(0)); }},
	    // With nothing queued, the next-section command arms a section only once the song has ticked; the rig's
	    // transport has not, so legacy leaves the log as it was, and so must the port.
	    {"next_section",
		 {Step::turn(deluge::ui::widgets::core::EncoderRole::Select, 1)},
		 [](auto& a) { a.next_section_command(1); },
		 false,
		 false},
	    {"repeats_til_launch",
		 {p(16, 7, true), p(16, 7, false), Step::turn(deluge::ui::widgets::core::EncoderRole::Select, 2)},
		 [](auto& a) {
		     a.toggle(clip_at(7), false);
		     a.next_section_command(2);
	     }},
	};
}

/// @brief The launch log and the song after @p steps fed to the session view, a frame (its tick) after each.
std::string legacy_after(ss::ShimSide& legacy, const std::vector<diff::Step>& steps) {
	legacy.enter();
	uint32_t at = diff::kFirstFrameMs;
	(void)legacy.frame(at);
	for (const diff::Step& s : steps) {
		legacy.feed(s, ++at);
		(void)legacy.frame(at); // a frame after each step, as the differential reads them
	}
	return ss::song_digest() + " | " + ss::launch_log();
}

/// @brief Which tracks mute and solo in the arrangement, by index: "M1 S0" and the like, "none" for none; and whether
///        the song is soloing.
std::string arrangement_mutes() {
	std::string out;
	int32_t index = 0;
	for (const Output* output = currentSong->live.media.first_output; output != nullptr;
	     output = output->next, ++index) {
		if (output->mutedInArrangementMode) {
			out += std::format("M{} ", index);
		}
		if (output->soloingInArrangementMode) {
			out += std::format("S{} ", index);
		}
	}
	return (out.empty() ? std::string{"none "} : out)
	       + (currentSong->anyOutputsSoloingInArrangement ? "soloing" : "not soloing");
}

} // namespace

// clang-format off
describe clip_launch("scenes/session the host's LaunchActions against the session view's pads", $ {
	it("leaves the launch log the session view's press leaves, stopped and playing", _ {
		ss::Rig rig;
		g_rig = &rig;
		deluge::ui::scenes::spec::PopupCapture popups;
		ss::ShimSide legacy{enter_eight_clips, popups};
		for (const bool playing : {false, true}) {
			g_playing = playing;
			for (const Pair& pair : pairs()) {
				const std::string want = legacy_after(legacy, pair.legacy);
				const std::string untouched = legacy_after(legacy, {});
				if (playing ? pair.acts_playing : pair.acts_stopped) {
					expect(pair.name + " " + want).not_().to_equal(pair.name + " " + untouched);
				}
				pair.port(deluge::ports::launch_actions());
				expect(pair.name + (playing ? " playing " : " stopped ") + ss::song_digest() + " | " + ss::launch_log())
				    .to_equal(pair.name + (playing ? " playing " : " stopped ") + want);
			}
		}
		g_playing = false;
		g_rig = nullptr;
	});

	it("launches the same from a status press that waits behind another event as from one that goes live at once", _ {
		// Review Focus 1, at the granularity the host rig has: its transport does not advance with the clock, so the
		// launch tick a device bench would time is out of reach here. What the shell itself adds under load is pinned: a
		// claimed status pad goes live at the press unless input is already waiting in the tick, when it is routed at
		// the frame instead (`Shell::live_pad_open`). Both must leave the same launch, stopped and playing, plain and
		// with SHIFT (the immediate launch). The press going live at once is legacy's, by `session_differential_spec`.
		const auto log_after = [](bool playing, bool shift, bool behind_another) {
			deluge::ui::test::session::Rig r{ss::SongKind::EightClips};
			if (playing) {
				ss::Rig::play();
			}
			seat_root(deluge::ui::scenes::root_kind::kSession);
			(void)deluge::gui::ui::shellRootView.open(deluge::ui::scenes::root_kind::kSession);
			(void)deluge::gui::ui::shellRootView.timerCallback();
			if (shift) {
				(void)deluge::gui::ui::shellRootView.buttonAction(deluge::hid::button::SHIFT, true);
				if (!behind_another) {
					(void)deluge::gui::ui::shellRootView.timerCallback();
				}
			}
			else if (behind_another) {
				// An unrelated event in the same tick: Y_ENC's press, which the session takes as nothing on its own.
				(void)deluge::gui::ui::shellRootView.buttonAction(deluge::hid::button::Y_ENC, true);
			}
			matrixDriver.padStates[kDisplayWidth][5] = true;
			(void)deluge::gui::ui::shellRootView.padAction(kDisplayWidth, 5, 64);
			(void)deluge::gui::ui::shellRootView.timerCallback();
			matrixDriver.padStates[kDisplayWidth][5] = false;
			(void)deluge::gui::ui::shellRootView.padAction(kDisplayWidth, 5, 0);
			(void)deluge::gui::ui::shellRootView.timerCallback();
			if (shift) {
				(void)deluge::gui::ui::shellRootView.buttonAction(deluge::hid::button::SHIFT, false);
			}
			else if (behind_another) {
				(void)deluge::gui::ui::shellRootView.buttonAction(deluge::hid::button::Y_ENC, false);
			}
			(void)deluge::gui::ui::shellRootView.timerCallback();
			return ss::song_digest() + " | " + ss::launch_log();
		};
		for (const bool playing : {false, true}) {
			for (const bool shift : {false, true}) {
				const std::string at_once = log_after(playing, shift, false);
				const std::string behind = log_after(playing, shift, true);
				expect(behind).to_equal(at_once);
			}
		}
	});

	it("stops and resumes the arrangement's clips as the mutes and solos change while it plays", _ {
		// Per track, its active clip's play state while the arrangement plays: `p` playing (active if no solo), `s`
		// stopped, `-` no clip. The literals are what the arranger's status pads left (checked against the base's
		// arranger once, as written): the kit stops and resumes; the synth's solo stops every other track, and its
		// end resumes each one whose instance is under the playhead.
		ar::Rig rig;
		ar::ShimSide live{rig};
		live.playing = true;
		live.enter();
		(void)live.frame(diff::kFirstFrameMs + 200);
		const auto clips = [] {
			std::string out;
			for (const Output* output = currentSong->live.media.first_output; output != nullptr;
			     output = output->next) {
				const Clip* const clip = output->getActiveClip();
				out += clip == nullptr ? '-' : clip->activeIfNoSolo ? 'p' : 's';
			}
			return out;
		};
		auto& launch = deluge::ports::launch_actions();
		std::vector<std::string> got{clips()};
		launch.mute_in_arrangement(ar::track(1));
		got.push_back(clips());
		launch.mute_in_arrangement(ar::track(1));
		got.push_back(clips());
		launch.solo_in_arrangement(ar::track(0));
		got.push_back(clips());
		launch.solo_in_arrangement(ar::track(0));
		got.push_back(clips());
		std::string text;
		for (const std::string& g : got) {
			text += g + ' ';
		}
		expect(text).to_equal(std::string{"ppssps psssps ppssps psssss ppssps "});
	});

	it("leaves no track soloing after a solo twice, stopped and playing", _ {
		ar::Rig rig;
		ar::ShimSide live{rig};
		auto& launch = deluge::ports::launch_actions();
		for (const bool playing : {false, true}) {
			live.playing = playing;
			live.enter();
			launch.solo_in_arrangement(ar::track(1));
			expect(arrangement_mutes()).to_equal(std::string{"S1 soloing"});
			launch.solo_in_arrangement(ar::track(1));
			expect(arrangement_mutes()).to_equal(std::string{"none not soloing"});
		}
	});

	it("arms a track and disarms it", _ {
		ar::Rig rig;
		auto& launch = deluge::ports::launch_actions();
		const auto armed = [] {
			return std::format("{}", currentSong->getOutputFromIndex(2)->armedForRecording ? "armed" : "not armed");
		};
		launch.arm_track(ar::track(2));
		expect(armed()).to_equal(std::string{"armed"});
		launch.arm_track(ar::track(2));
		expect(armed()).to_equal(std::string{"not armed"});
	});

	it("clamps a section's repeats to legacy's range", _ {
		ss::Rig rig{ss::SongKind::EightClips};
		auto& launch = deluge::ports::launch_actions();
		launch.set_section_repeats(1, 12000);
		expect(static_cast<int32_t>(currentSong->project.arrangement.sections[1].num_repetitions)).to_equal(9999);
		launch.set_section_repeats(1, -7);
		expect(static_cast<int32_t>(currentSong->project.arrangement.sections[1].num_repetitions)).to_equal(-2);
	});
});
// clang-format on

DELUGE_SPEC(clip_launch_spec, clip_launch)
