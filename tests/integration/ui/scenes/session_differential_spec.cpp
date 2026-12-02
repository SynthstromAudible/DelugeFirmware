/// @file
/// @brief `SessionScene` against legacy `SessionView`, case by case, through the differential driver.
///
/// Each case names the completeness-ledger row it closes (the ledger is kept beside the branch, not in the tree) and
/// the song it plays on, and runs with the song stopped and again playing. A case whose row is still open plays into
/// legacy alone, which proves its steps reach the view; the task that ports the row runs it against the scene.

#include "support/differential/differential.h"
#include "support/differential/frozen.h"
#include "support/preset_card.h"
#include "support/session_rig.h"

#include "cppspec.hpp"

#include <algorithm>
#include <array>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <fstream>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "support/spec_main.h"

namespace diff = deluge::ui::test::differential;
namespace ss = deluge::ui::test::session;
using deluge::ui::shell::ButtonId;
using deluge::ui::widgets::core::EncoderRole;

namespace {

/// @brief A case, the song it plays on and the completeness-ledger row it closes; open until that row's task ports it.
/// @brief A mode the song menu enters before a case's steps.
enum class Mode : uint8_t { None, MenuLearn, MenuLearnGrid, Macros };

struct LedgerCase {
	diff::Case c;
	ss::SongKind song;
	int ledger_row;
	Mode mode = Mode::None;
	bool loads = false; ///< a preset read off the card lands across the case's waits (`ss::g_settle_loads`)
};

/// @brief Builds a case's steps as a parity script writes them.
struct Steps {
	std::vector<diff::Step> s;
	Steps& tap(ButtonId b) {
		s.push_back(diff::Step::press(b, true));
		s.push_back(diff::Step::press(b, false));
		return *this;
	}
	Steps& hold(ButtonId b) {
		s.push_back(diff::Step::press(b, true));
		return *this;
	}
	Steps& release(ButtonId b) {
		s.push_back(diff::Step::press(b, false));
		return *this;
	}
	/// @brief @p held down, @p b tapped, @p held up.
	Steps& chord(ButtonId held, ButtonId b) { return hold(held).tap(b).release(held); }
	Steps& pad(uint8_t x, uint8_t y) { return down(x, y).up(x, y); }
	Steps& down(uint8_t x, uint8_t y) {
		s.push_back(diff::Step::pad(x, y, true));
		return *this;
	}
	Steps& up(uint8_t x, uint8_t y) {
		s.push_back(diff::Step::pad(x, y, false));
		return *this;
	}
	/// @brief A pad pressed and held @p ms before it is let go: past a tap, a held pad's timer.
	Steps& long_pad(uint8_t x, uint8_t y, uint16_t ms) { return wait_down(x, y, ms).up(x, y); }
	/// @brief A pad pressed and still held @p ms later.
	Steps& wait_down(uint8_t x, uint8_t y, uint16_t ms) {
		s.push_back(diff::Step::pad(x, y, true).then_wait(ms));
		return *this;
	}
	/// @brief A button pressed and held @p ms: RECORD's arming view.
	Steps& hold_for(ButtonId b, uint16_t ms) {
		s.push_back(diff::Step::press(b, true).then_wait(ms));
		return *this;
	}
	Steps& turn(EncoderRole role, int8_t detents) {
		s.push_back(diff::Step::turn(role, detents));
		return *this;
	}
	/// @brief @p ms pass after the last step: a preset read off the card lands meanwhile.
	Steps& wait(uint16_t ms) {
		s.back() = s.back().then_wait(ms);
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
void enter_legacy_view() {
	g_rig->reseed(g_song);
	if (g_prepare != nullptr) {
		g_prepare();
	}
	if (g_playing) {
		ss::Rig::play();
	}
}

std::vector<LedgerCase> cases() {
	using K = ss::SongKind;
	std::vector<LedgerCase> out;
	auto add = [&](std::string name, K song, int row, Steps steps, Mode mode = Mode::None) {
		out.push_back({{.name = std::move(name), .steps = std::move(steps.s)}, song, row, mode});
	};
	// A case whose synth or kit reads its preset off the card, which lands across its waits.
	auto add_loading = [&](std::string name, K song, int row, Steps steps) {
		out.push_back({{.name = std::move(name), .steps = std::move(steps.s)}, song, row, Mode::None, true});
	};
	// S1-S5: the status pads.
	add("status_tap", K::EightClips, 1, Steps{}.pad(16, 7).pad(16, 6).pad(16, 7));
	add("status_shift", K::EightClips, 2, Steps{}.hold(ButtonId::Shift).pad(16, 5).release(ButtonId::Shift));
	add("status_solo", K::EightClips, 3, Steps{}.hold(ButtonId::XEnc).pad(16, 4).pad(16, 4).release(ButtonId::XEnc));
	add("status_record_arm", K::EightClips, 4, Steps{}.hold(ButtonId::Record).pad(16, 3).release(ButtonId::Record));
	add("status_held_select", K::EightClips, 31, Steps{}.down(16, 6).tap(ButtonId::SelectEnc).up(16, 6));
	// S8-S14: sections.
	add("section_tap", K::EightClips, 8, Steps{}.pad(17, 6).pad(17, 2));
	add("section_shift_cycle", K::EightClips, 9,
	    Steps{}.hold(ButtonId::Shift).pad(17, 7).pad(17, 7).pad(17, 0).release(ButtonId::Shift));
	add("section_repeats", K::EightClips, 10,
	    Steps{}
	        .wait_down(17, 5, 400)
	        .turn(EncoderRole::Select, 2)
	        .turn(EncoderRole::Select, -5)
	        .tap(ButtonId::SelectEnc)
	        .up(17, 5));
	add("section_with_clip_held", K::EightClips, 12, Steps{}.down(0, 6).pad(17, 6).up(0, 6));
	add("next_section", K::EightClips, 13, Steps{}.turn(EncoderRole::Select, 1).turn(EncoderRole::Select, 1));
	// S16-S21, S25, S27, S32, S44: the main pads.
	add("clip_held", K::EightClips, 16, Steps{}.long_pad(3, 7, 600));
	add("clip_tap_enters", K::EightClips, 17, Steps{}.pad(3, 7));
	// S87-S89, Review Focus 4: a tap enters each kind of clip, the transition the host drives under way.
	add("enter_synth", K::EightClips, 87, Steps{}.pad(3, 0));
	add("enter_kit", K::EightClips, 87, Steps{}.pad(3, 3));
	add("enter_midi", K::EightClips, 87, Steps{}.pad(3, 5));
	add("enter_cv", K::EightClips, 87, Steps{}.pad(3, 6));
	add("enter_scrolled", K::EightClips, 87, Steps{}.turn(EncoderRole::Vertical, -1).pad(3, 2));
	add("enter_late_release", K::EightClips, 17, Steps{}.long_pad(3, 0, 600).pad(3, 1));
	add("new_track", K::Boot, 19, Steps{}.long_pad(0, 6, 600));
	add("clone", K::EightClips, 20, Steps{}.down(0, 7).pad(0, 0).up(0, 7));
	add("pending_overdub", K::EightClips, 21, Steps{}.hold(ButtonId::Record).pad(0, 5).release(ButtonId::Record));
	add("arming_view", K::EightClips, 22, Steps{}.hold_for(ButtonId::Record, 600).release(ButtonId::Record));
	add("arrangement_insert", K::EightClips, 25, Steps{}.down(0, 7).tap(ButtonId::Session).up(0, 7));
	add("delete", K::EightClips, 27, Steps{}.down(0, 6).tap(ButtonId::Save).up(0, 6));
	add("convert", K::EightClips, 32, Steps{}.down(0, 7).tap(ButtonId::SelectEnc).up(0, 7));
	add("colour", K::EightClips, 45,
	    Steps{}
	        .hold(ButtonId::Shift)
	        .wait_down(0, 7, 600)
	        .release(ButtonId::Shift)
	        .turn(EncoderRole::Vertical, 1)
	        .turn(EncoderRole::Vertical, 2)
	        .up(0, 7));
	// S34-S36: type and preset.
	add("type_change", K::EightClips, 35,
	    Steps{}.down(0, 2).tap(ButtonId::Midi).tap(ButtonId::Cv).tap(ButtonId::Kit).up(0, 2));
	add("preset_step", K::EightClips, 34, Steps{}.down(0, 2).turn(EncoderRole::Select, 1).up(0, 2));
	// S44, S46-S47: encoders.
	add("transpose", K::EightClips, 44,
	    Steps{}.hold(ButtonId::YEnc).turn(EncoderRole::Vertical, 1).release(ButtonId::YEnc));
	add("scroll", K::EightClips, 46, Steps{}.turn(EncoderRole::Vertical, -1).turn(EncoderRole::Vertical, 1));
	add("zoom", K::EightClips, 47,
	    Steps{}.hold(ButtonId::XEnc).release(ButtonId::XEnc).turn(EncoderRole::Horizontal, 1));
	add("affect_entire", K::EightClips, 40, Steps{}.tap(ButtonId::AffectEntire).tap(ButtonId::AffectEntire));
	// S26, S67-S81: the grid layout.
	add("layout_switch", K::EightClips, 26, Steps{}.layout().layout(-1));
	// Review Focus 3: the layout switched with a hold up ends the hold as legacy's switch does, nothing left armed, no
	// repeats editor open, no pad stuck: each case presses on afterwards to show it.
	add("layout_clip_held", K::EightClips, 26, Steps{}.wait_down(3, 7, 600).layout().up(3, 7).pad(3, 6));
	add("layout_section_held", K::EightClips, 26,
	    Steps{}.wait_down(17, 5, 400).layout().up(17, 5).turn(EncoderRole::Select, 1));
	add("layout_arming_view", K::EightClips, 26,
	    Steps{}.hold_for(ButtonId::Record, 600).layout().release(ButtonId::Record).pad(16, 3));
	add("layout_grid_clip_held", K::EightClips, 26,
	    Steps{}.layout().pad(17, 6).down(1, 1).layout(-1).up(1, 1).pad(3, 6));
	add("grid_modes", K::EightClips, 67, Steps{}.layout().pad(17, 7).pad(17, 6).down(17, 7).up(17, 7));
	add("grid_launch", K::EightClips, 68, Steps{}.layout().pad(17, 7).pad(0, 0).pad(1, 1).pad(0, 0));
	add("grid_launch_shift", K::EightClips, 69,
	    Steps{}.layout().pad(17, 7).hold(ButtonId::Shift).pad(2, 0).release(ButtonId::Shift));
	add("grid_edit", K::EightClips, 74, Steps{}.layout().pad(17, 6).down(0, 0).pad(0, 3).up(0, 0));
	add("grid_scroll", K::EightClips, 79,
	    Steps{}
	        .layout()
	        .turn(EncoderRole::Horizontal, 1)
	        .turn(EncoderRole::Vertical, 1)
	        .turn(EncoderRole::Vertical, -1));
	add("grid_track_colour", K::EightClips, 80,
	    Steps{}
	        .layout()
	        .hold(ButtonId::Shift)
	        .down(1, 0)
	        .release(ButtonId::Shift)
	        .turn(EncoderRole::Vertical, 1)
	        .up(1, 0));
	// S82: the grid's explode into a clip, from an Edit-mode tap or CLIP with a clip held.
	add("grid_enter", K::EightClips, 82, Steps{}.layout().pad(17, 6).pad(0, 7));
	add("grid_enter_audio", K::EightClips, 82, Steps{}.layout().pad(17, 6).pad(5, 7));
	add("grid_clip_button_held", K::EightClips, 38,
	    Steps{}.layout().pad(17, 6).down(2, 5).tap(ButtonId::Clip).up(2, 5));
	// S75: the grid's new-track column (x 6, after the six tracks), New Clip Type over it while its pad is held.
	add("grid_new_track_turn", K::EightClips, 75,
	    Steps{}
	        .layout()
	        .pad(17, 7)
	        .down(6, 7)
	        .turn(EncoderRole::Select, 1)
	        .turn(EncoderRole::Select, 1)
	        .up(6, 7)
	        .pad(6, 6));
	add("grid_new_track_ends", K::EightClips, 75,
	    Steps{}
	        .layout()
	        .pad(17, 7)
	        .down(6, 5)
	        .turn(EncoderRole::Select, -1)
	        .turn(EncoderRole::Select, -1)
	        .turn(EncoderRole::Select, 1)
	        .turn(EncoderRole::Select, 1)
	        .turn(EncoderRole::Select, 1)
	        .turn(EncoderRole::Select, 1)
	        .turn(EncoderRole::Select, 1)
	        .up(6, 5));
	add("grid_new_track_button", K::EightClips, 75,
	    Steps{}.layout().pad(17, 6).down(6, 7).tap(ButtonId::Midi).up(6, 7).pad(0, 0));
	add("grid_new_track_held", K::EightClips, 75,
	    Steps{}.layout().pad(17, 6).down(6, 7).tap(ButtonId::Cv).turn(EncoderRole::Vertical, 1).up(6, 7));
	add("grid_new_track_back", K::EightClips, 75,
	    Steps{}.layout().pad(17, 7).down(6, 7).tap(ButtonId::Back).up(6, 7).pad(0, 0));
	add("grid_new_track_gap", K::EightClips, 75, Steps{}.layout().pad(17, 7).pad(7, 7).pad(0, 0));
	// A synth or kit reads its preset off the card first: each case gives it 400 ms to land.
	add_loading("grid_new_track_synth", K::EightClips, 75,
	            Steps{}.layout().pad(17, 7).down(6, 7).tap(ButtonId::Synth).wait(400).up(6, 7).pad(1, 1));
	// F1: a synth or kit that lands after its pad is up is selected, not left held, whether a type button or the
	// pad's release chose it.
	add_loading("grid_new_track_synth_let_go", K::EightClips, 75,
	            Steps{}.layout().pad(17, 7).down(6, 7).tap(ButtonId::Synth).up(6, 7).wait(400).pad(1, 1));
	add_loading("grid_new_track_synth_release", K::EightClips, 75,
	            Steps{}.layout().pad(17, 6).down(6, 7).up(6, 7).wait(400).pad(1, 1));
	add_loading("grid_new_track_kit_launch", K::EightClips, 75,
	            Steps{}.layout().pad(17, 7).down(6, 7).turn(EncoderRole::Select, 1).up(6, 7).wait(400).pad(0, 0));
	// S82-S84: macros and learn.
	add("learn_held", K::EightClips, 85, Steps{}.hold(ButtonId::Learn).pad(16, 7).pad(17, 6).release(ButtonId::Learn));
	add("learn_held_input", K::EightClips, 85,
	    Steps{}.hold(ButtonId::Learn).wait_down(3, 2, 20).up(3, 2).pad(16, 1).release(ButtonId::Learn));
	add("learn_audio_input", K::EightClips, 85, Steps{}.hold(ButtonId::Learn).pad(3, 7).release(ButtonId::Learn));
	add("learn_grid_section", K::EightClips, 72,
	    Steps{}.layout().pad(17, 7).hold(ButtonId::Learn).wait_down(16, 5, 20).up(16, 5).release(ButtonId::Learn));
	add("learn_grid_input", K::EightClips, 72,
	    Steps{}.layout().hold(ButtonId::Learn).wait_down(0, 7, 20).up(0, 7).pad(16, 6).release(ButtonId::Learn));
	add("learn_grid_launch_input", K::EightClips, 72,
	    Steps{}.layout().pad(17, 7).hold(ButtonId::Learn).wait_down(1, 7, 20).up(1, 7).release(ButtonId::Learn));
	add("learn_grid_audio_input", K::EightClips, 72,
	    Steps{}.layout().pad(17, 7).hold(ButtonId::Learn).pad(5, 7).release(ButtonId::Learn));
	add("learn_menu_rows", K::EightClips, 85, Steps{}.wait_down(16, 3, 20).up(16, 3).pad(17, 0).pad(3, 1),
	    Mode::MenuLearn);
	add("learn_menu_switch_refused", K::EightClips, 85, Steps{}.layout().pad(3, 1), Mode::MenuLearn);
	add("learn_menu_grid", K::EightClips, 85,
	    Steps{}.wait_down(0, 7, 20).up(0, 7).wait_down(16, 6, 20).up(16, 6).pad(17, 6).wait_down(1, 7, 20).up(1, 7),
	    Mode::MenuLearnGrid);
	add("learn_menu_audio", K::EightClips, 85, Steps{}.pad(3, 7), Mode::MenuLearn);
	add("learn_menu_grid_audio", K::EightClips, 85, Steps{}.pad(17, 6).pad(5, 7), Mode::MenuLearnGrid);
	add("learn_menu_grid_scroll", K::EightClips, 86,
	    Steps{}.turn(EncoderRole::Horizontal, 1).turn(EncoderRole::Vertical, 1).pad(0, 6), Mode::MenuLearnGrid);
	add("learn_held_still", K::EightClips, 85,
	    Steps{}
	        .hold(ButtonId::Learn)
	        .turn(EncoderRole::Vertical, -1)
	        .turn(EncoderRole::Select, 1)
	        .release(ButtonId::Learn));
	// S83-S84, S86: the macros, configured from the song menu over the grid.
	add("macros_assign", K::EightClips, 83,
	    Steps{}.pad(16, 2).pad(0, 7).pad(0, 7).pad(0, 7).pad(1, 6).pad(16, 2).pad(16, 4).pad(3, 7).pad(16, 4),
	    Mode::Macros);
	add("macros_cycle", K::EightClips, 83,
	    Steps{}.pad(16, 0).pad(2, 7).pad(2, 7).pad(2, 7).pad(2, 7).pad(2, 7).pad(0, 0), Mode::Macros);
	add("macros_scroll_modes", K::EightClips, 86,
	    Steps{}
	        .turn(EncoderRole::Horizontal, 1)
	        .pad(16, 1)
	        .pad(0, 7)
	        .turn(EncoderRole::Vertical, 1)
	        .pad(17, 7)
	        .pad(17, 6),
	    Mode::Macros);
	// S38-S39: the view buttons.
	add("clip_button", K::EightClips, 38, Steps{}.tap(ButtonId::Clip));
	add("clip_button_after_hold", K::EightClips, 38, Steps{}.long_pad(3, 5, 600).tap(ButtonId::Clip));
	add("keyboard_button", K::EightClips, 39, Steps{}.tap(ButtonId::Keyboard));
	add("session_release", K::EightClips, 24, Steps{}.tap(ButtonId::Session));
	add("select_song_menu", K::EightClips, 15, Steps{}.tap(ButtonId::SelectEnc));
	return out;
}

/// @brief The cases the scene ports so far, by name: run against legacy, frame by frame.
constexpr auto kPorted = std::to_array<std::string_view>({
    "status_tap",
    "status_shift",
    "status_solo",
    "status_record_arm",
    "section_tap",
    "section_shift_cycle",
    "section_repeats",
    "section_with_clip_held",
    "next_section",
    "clip_held",
    "clone",
    "pending_overdub",
    "arming_view",
    "delete",
    "convert",
    "colour",
    "type_change",
    "preset_step",
    "scroll",
    "layout_switch",
    "grid_modes",
    "grid_launch",
    "grid_launch_shift",
    "grid_edit",
    "grid_scroll",
    "grid_track_colour",
    "layout_section_held",
    "layout_grid_clip_held",
    "clip_tap_enters",
    "enter_synth",
    "enter_kit",
    "enter_midi",
    "enter_cv",
    "enter_scrolled",
    "enter_late_release",
    "grid_enter",
    "grid_enter_audio",
    "grid_clip_button_held",
    "grid_new_track_turn",
    "grid_new_track_ends",
    "grid_new_track_button",
    "grid_new_track_held",
    "grid_new_track_back",
    "grid_new_track_gap",
    "grid_new_track_synth",
    "grid_new_track_synth_let_go",
    "grid_new_track_synth_release",
    "grid_new_track_kit_launch",
    "clip_button",
    "clip_button_after_hold",
    "keyboard_button",
    "session_release",
    "arrangement_insert",
    "layout_clip_held",
    "layout_arming_view",
    "learn_held",
    "status_held_select",
    "select_song_menu",
    "transpose",
    "zoom",
    "affect_entire",
    "new_track",
    "learn_held_input",
    "learn_audio_input",
    "learn_grid_section",
    "learn_grid_input",
    "learn_grid_launch_input",
    "learn_grid_audio_input",
    "learn_menu_rows",
    "learn_menu_switch_refused",
    "learn_menu_grid",
    "learn_menu_audio",
    "learn_menu_grid_audio",
    "learn_menu_grid_scroll",
    "learn_held_still",
    "macros_assign",
    "macros_cycle",
    "macros_scroll_modes",
});

[[nodiscard]] bool ported(const LedgerCase& lc) {
	return std::ranges::find(kPorted, std::string_view{lc.c.name}) != kPorted.end();
}

/// @brief Where legacy's frozen answers are (`tests/golden/README.md`): each case's frames, stopped and playing, with
///        the view's LEDs and launch log, recorded from the live `SessionView` while `SESSION_ORACLE_OUT` is set.
std::filesystem::path oracle_dir() {
	return std::filesystem::path{GOLDEN_ROOT} / "ui" / "session_oracle";
}

/// @brief The frozen frames for @p name, or none when there is no such file or it does not decode.
std::optional<std::vector<diff::Frame>> frozen(std::string_view name) {
	const std::optional<std::string> text = diff::read_file(oracle_dir() / diff::frozen_file_name(name));
	return text ? diff::frozen_decode(*text) : std::nullopt;
}

/// @brief @p frames without the LEDs (the model's `leds=` part), which only the root view's shell compares.
std::vector<diff::Frame> without_leds(std::vector<diff::Frame> frames) {
	for (diff::Frame& f : frames) {
		if (const size_t at = f.model.find(" | leds="); at != std::string::npos) {
			f.model.erase(at);
		}
	}
	return frames;
}

/// @brief A case's name for one run: stopped or playing.
std::string run_name(std::string_view name, bool playing) {
	return std::format("{} ({})", name, playing ? "playing" : "stopped");
}

/// @brief Legacy's entry to @p mode, as the song menu's item enters it.
void (*legacy_mode(Mode mode))() {
	switch (mode) {
	case Mode::MenuLearn:
		return +[] { (void)sessionView.enterMidiLearnMode(); };
	case Mode::MenuLearnGrid:
		return +[] {
			currentSong->persistentView.sessionLayout = SessionLayoutType::SessionLayoutTypeGrid;
			(void)sessionView.enterMidiLearnMode();
		};
	case Mode::Macros:
		return +[] { sessionView.enterMacrosConfigMode(); };
	case Mode::None:
		break;
	}
	return nullptr;
}

/// @brief The scene's entry to @p mode, which the song menu's item reaches through `SongActions`.
void (*scene_mode(Mode mode))() {
	switch (mode) {
	case Mode::MenuLearn:
		return +[] { (void)deluge::ui::scenes::session::session_scene().enter_midi_learn(); };
	case Mode::MenuLearnGrid:
		return +[] {
			currentSong->persistentView.sessionLayout = SessionLayoutType::SessionLayoutTypeGrid;
			(void)deluge::ui::scenes::session::session_scene().enter_midi_learn();
		};
	case Mode::Macros:
		return +[] { deluge::ui::scenes::session::session_scene().enter_macros_config(); };
	case Mode::None:
		break;
	}
	return nullptr;
}

/// @brief Play @p lc into @p legacy, a frame after each step.
void play_into(const LedgerCase& lc, ss::LegacySide& legacy) {
	g_song = lc.song;
	ss::g_settle_loads = lc.loads;
	legacy.after_enter = legacy_mode(lc.mode);
	legacy.enter();
	uint32_t at = diff::kFirstFrameMs;
	(void)legacy.frame(at);
	for (const diff::Step& s : lc.c.steps) {
		at += 1;
		legacy.feed(s, at);
		at += s.wait_ms;
		(void)legacy.frame(at);
	}
}

/// @brief A seeded walk over the view's whole input: every pad, the buttons the view and its services take, the three
///        encoders, and waits past a hold's timers. Each pad or button pressed is let go later in the walk or at its
///        end, so nothing stays down into the next case.
std::vector<diff::Step> walk(uint32_t seed, size_t length) {
	uint32_t state = seed * 2654435761u + 1;
	auto next = [&](uint32_t n) {
		state = state * 1664525u + 1013904223u;
		return (state >> 8) % n;
	};
	constexpr std::array kButtons{ButtonId::Shift,    ButtonId::XEnc,      ButtonId::YEnc,         ButtonId::Record,
	                              ButtonId::Session,  ButtonId::SelectEnc, ButtonId::Save,         ButtonId::Synth,
	                              ButtonId::Kit,      ButtonId::Midi,      ButtonId::Cv,           ButtonId::Clip,
	                              ButtonId::Keyboard, ButtonId::Learn,     ButtonId::AffectEntire, ButtonId::Load,
	                              ButtonId::Play,     ButtonId::Back};
	constexpr std::array kEncoders{EncoderRole::Select, EncoderRole::Horizontal, EncoderRole::Vertical};
	std::vector<diff::Step> out;
	std::vector<std::pair<uint8_t, uint8_t>> pads_down;
	std::vector<ButtonId> buttons_down;
	for (size_t i = 0; i < length; ++i) {
		switch (next(5)) {
		case 0:
		case 1: {
			if (!pads_down.empty() && next(2) == 0) {
				const size_t k = next(static_cast<uint32_t>(pads_down.size()));
				out.push_back(diff::Step::pad(pads_down[k].first, pads_down[k].second, false));
				pads_down.erase(pads_down.begin() + static_cast<std::ptrdiff_t>(k));
				break;
			}
			const auto x = static_cast<uint8_t>(next(18));
			const auto y = static_cast<uint8_t>(next(8));
			if (std::ranges::find(pads_down, std::pair{x, y}) != pads_down.end()) {
				break;
			}
			diff::Step step = diff::Step::pad(x, y, true);
			if (next(4) == 0) {
				step = step.then_wait(static_cast<uint16_t>(100 + next(600)));
			}
			out.push_back(step);
			pads_down.emplace_back(x, y);
			break;
		}
		case 2: {
			const ButtonId b = kButtons[next(kButtons.size())];
			if (auto down = std::ranges::find(buttons_down, b); down != buttons_down.end()) {
				out.push_back(diff::Step::press(b, false));
				buttons_down.erase(down);
				break;
			}
			diff::Step step = diff::Step::press(b, true);
			if (b == ButtonId::Record && next(3) == 0) {
				step = step.then_wait(600);
			}
			out.push_back(step);
			buttons_down.push_back(b);
			break;
		}
		case 3:
			if (!buttons_down.empty()) {
				out.push_back(diff::Step::press(buttons_down.back(), false));
				buttons_down.pop_back();
				break;
			}
			[[fallthrough]];
		default: {
			// SELECT reaches the view a detent at a time; the scroll encoders an accumulated turn.
			const EncoderRole role = kEncoders[next(kEncoders.size())];
			const auto size = static_cast<int8_t>(role == EncoderRole::Select ? 1 : 1 + next(2));
			out.push_back(diff::Step::turn(role, static_cast<int8_t>(next(2) == 0 ? -size : size)));
			break;
		}
		}
	}
	for (const auto& [x, y] : pads_down) {
		out.push_back(diff::Step::pad(x, y, false));
	}
	for (const ButtonId b : buttons_down) {
		out.push_back(diff::Step::press(b, false));
	}
	return out;
}

/// @brief A seeded walk, as the walks example runs it.
diff::Case walk_case(uint32_t seed, ss::SongKind song, bool playing) {
	return diff::Case{
	    .name = run_name(std::format("walk {} {}", seed, song == ss::SongKind::Boot ? "boot" : "eight"), playing),
	    .steps = walk(seed * 2 + (song == ss::SongKind::Boot ? 1 : 0), 60)};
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
	void (*legacy_exit)();
	void (*scene_exit)();
	Steps after;
};
/// @brief The ways out of learn and macros whose grid mode and layout are checked.
std::vector<Exit> mode_exits() {
	return {
    {"learn from the grid's edit mode", Mode::MenuLearnGrid, Steps{}.pad(17, 6),
     +[] { sessionView.exitMidiLearnMode(); },
     +[] { deluge::ui::scenes::session::session_scene().exit_midi_learn(); }, Steps{}.pad(1, 7)},
    {"learn in the rows", Mode::MenuLearn, Steps{}.down(16, 2), +[] { sessionView.exitMidiLearnMode(); },
     +[] { deluge::ui::scenes::session::session_scene().exit_midi_learn(); }, Steps{}.up(16, 2).pad(16, 2)},
    {"macros back to the rows", Mode::Macros, Steps{}.pad(16, 3).pad(0, 7),
     +[] { sessionView.exitMacrosConfigMode(); },
     +[] { deluge::ui::scenes::session::session_scene().exit_macros_config(); }, Steps{}.pad(3, 7)},
};
}

describe session_differential("scenes/session SessionScene against SessionView's frames", $ {
	write_presets_once();
	it("plays every open case into legacy, stopped and playing, which shows a frame for each step", _ {
		ss::g_settle_loads = false;
		ss::Rig rig;
		g_rig = &rig;
		ss::LegacySide legacy{enter_legacy_view};
		for (const bool playing : {false, true}) {
			g_playing = playing;
			for (const LedgerCase& lc : cases()) {
				if (!ported(lc)) {
					play_into(lc, legacy);
				}
				expect(lc.ledger_row).to_be_greater_than(0);
			}
		}
		g_playing = false;
		g_rig = nullptr;
	});

	it("agrees with legacy on every ported case, stopped and playing", _ {
		ss::g_settle_loads = false;
		ss::Rig rig;
		g_rig = &rig;
		ss::LegacySide legacy{enter_legacy_view};
		ss::SceneSide scene{enter_legacy_view, legacy.popups()};
		for (const bool playing : {false, true}) {
			g_playing = playing;
			for (const LedgerCase& lc : cases()) {
				if (!ported(lc)) {
					continue;
				}
				g_song = lc.song;
				ss::g_settle_loads = lc.loads;
				legacy.after_enter = legacy_mode(lc.mode);
				scene.after_enter = scene_mode(lc.mode);
				diff::Case c = lc.c;
				c.name += playing ? " (playing)" : " (stopped)";
				expect(diff::report(c, diff::run(c, legacy, scene))).to_equal(std::string{});
			}
		}
		g_playing = false;
		g_rig = nullptr;
	});

	it("agrees with legacy on seeded walks over the whole input, both songs, stopped and playing", _ {
		ss::g_settle_loads = false;
		ss::Rig rig;
		g_rig = &rig;
		ss::LegacySide legacy{enter_legacy_view};
		ss::SceneSide scene{enter_legacy_view, legacy.popups()};
		for (const bool playing : {false, true}) {
			g_playing = playing;
			for (uint32_t seed = 1; seed <= 8; ++seed) {
				for (const ss::SongKind song : {ss::SongKind::EightClips, ss::SongKind::Boot}) {
					g_song = song;
					diff::Case c{.name = std::format("walk {} {} ({})", seed, song == ss::SongKind::Boot ? "boot" : "eight",
					                                 playing ? "playing" : "stopped"),
					             .steps = walk(seed * 2 + (song == ss::SongKind::Boot ? 1 : 0), 60)};
					expect(diff::report(c, diff::run(c, legacy, scene))).to_equal(std::string{});
				}
			}
		}
		g_playing = false;
		g_rig = nullptr;
	});

	it("agrees with legacy on every ported case through the session's root view on the shared shell, LEDs included", _ {
		ss::g_settle_loads = false;
		ss::Rig rig;
		g_rig = &rig;
		ss::LegacySide legacy{enter_legacy_view};
		ss::ShimSide shim{enter_legacy_view, legacy.popups()};
		ss::g_digest_leds = true;
		for (const bool playing : {false, true}) {
			g_playing = playing;
			for (const LedgerCase& lc : cases()) {
				// Transposing shows the new root note as a popup unless `getRootUI() == &sessionView` (`Song`'s own
				// arm, an outside caller): the hosted view is that object from the flip on, compared there.
				if (!ported(lc) || lc.c.name == "transpose") {
					continue;
				}
				g_song = lc.song;
				ss::g_settle_loads = lc.loads;
				legacy.after_enter = legacy_mode(lc.mode);
				shim.after_enter = scene_mode(lc.mode);
				diff::Case c = lc.c;
				c.name += playing ? " (playing, root view)" : " (stopped, root view)";
				expect(diff::report(c, diff::run(c, legacy, shim))).to_equal(std::string{});
			}
		}
		ss::g_digest_leds = false;
		g_playing = false;
		g_rig = nullptr;
	});

	it("records legacy's frames, LEDs and launch log for every case and walk, stopped and playing, when asked to", _ {
		ss::g_settle_loads = false;
		const char* const out = std::getenv("SESSION_ORACLE_OUT");
		if (out == nullptr || *out == '\0') {
			return; // freezing is a one-off: `SESSION_ORACLE_OUT=<dir>` writes the files
		}
		ss::Rig rig;
		g_rig = &rig;
		ss::LegacySide legacy{enter_legacy_view};
		ss::g_digest_leds = true;
		const auto write = [&](const diff::Case& c) {
			std::ofstream{std::filesystem::path{out} / diff::frozen_file_name(c.name)}
			    << diff::frozen_encode(diff::record(c, legacy));
		};
		for (const bool playing : {false, true}) {
			g_playing = playing;
			for (const LedgerCase& lc : cases()) {
				g_song = lc.song;
				ss::g_settle_loads = lc.loads;
				legacy.after_enter = legacy_mode(lc.mode);
				write(diff::Case{.name = run_name(lc.c.name, playing), .steps = lc.c.steps});
			}
			ss::g_settle_loads = false;
			legacy.after_enter = nullptr;
			for (uint32_t seed = 1; seed <= 8; ++seed) {
				for (const ss::SongKind song : {ss::SongKind::EightClips, ss::SongKind::Boot}) {
					g_song = song;
					write(walk_case(seed, song, playing));
				}
			}
		}
		ss::g_digest_leds = false;
		g_playing = false;
		g_rig = nullptr;
	});

	it("holds legacy's frames frozen for every ported case and walk, one frame before the steps and one after each", _ {
		for (const bool playing : {false, true}) {
			for (const LedgerCase& lc : cases()) {
				if (!ported(lc)) {
					continue;
				}
				const std::string name = run_name(lc.c.name, playing);
				const std::optional<std::vector<diff::Frame>> read = frozen(name);
				expect(read.has_value()).to_be_true(name + " is frozen");
				if (read) {
					expect(read->size()).to_equal(lc.c.steps.size() + 1);
				}
			}
			for (uint32_t seed = 1; seed <= 8; ++seed) {
				for (const ss::SongKind song : {ss::SongKind::EightClips, ss::SongKind::Boot}) {
					const diff::Case c = walk_case(seed, song, playing);
					const std::optional<std::vector<diff::Frame>> read = frozen(c.name);
					expect(read.has_value()).to_be_true(c.name + " is frozen");
					if (read) {
						expect(read->size()).to_equal(c.steps.size() + 1);
					}
				}
			}
		}
	});

	it("agrees with legacy's frozen frames on every ported case and walk on the scene's own shell", _ {
		ss::g_settle_loads = false;
		ss::Rig rig;
		g_rig = &rig;
		deluge::ui::scenes::spec::PopupCapture popups;
		ss::SceneSide scene{enter_legacy_view, popups};
		const auto compare = [&](const diff::Case& c) {
			const std::optional<std::vector<diff::Frame>> frames = frozen(c.name);
			if (!frames) {
				return; // reported by the example before
			}
			diff::FrozenSide legacy{without_leds(*frames)};
			expect(diff::report(c, diff::run(c, legacy, scene))).to_equal(std::string{});
		};
		for (const bool playing : {false, true}) {
			g_playing = playing;
			for (const LedgerCase& lc : cases()) {
				if (!ported(lc)) {
					continue;
				}
				g_song = lc.song;
				ss::g_settle_loads = lc.loads;
				scene.after_enter = scene_mode(lc.mode);
				compare(diff::Case{.name = run_name(lc.c.name, playing), .steps = lc.c.steps});
			}
			ss::g_settle_loads = false;
			scene.after_enter = nullptr;
			for (uint32_t seed = 1; seed <= 8; ++seed) {
				for (const ss::SongKind song : {ss::SongKind::EightClips, ss::SongKind::Boot}) {
					g_song = song;
					compare(walk_case(seed, song, playing));
				}
			}
		}
		g_playing = false;
		g_rig = nullptr;
	});

	it("agrees with legacy's frozen frames on every ported case through the root view, LEDs included", _ {
		ss::g_settle_loads = false;
		ss::Rig rig;
		g_rig = &rig;
		deluge::ui::scenes::spec::PopupCapture popups;
		ss::ShimSide shim{enter_legacy_view, popups};
		ss::g_digest_leds = true;
		for (const bool playing : {false, true}) {
			g_playing = playing;
			for (const LedgerCase& lc : cases()) {
				// Transposing pops the root note up unless `getRootUI() == &sessionView`: compared from the flip on.
				if (!ported(lc) || lc.c.name == "transpose") {
					continue;
				}
				const std::string name = run_name(lc.c.name, playing);
				const std::optional<std::vector<diff::Frame>> frames = frozen(name);
				if (!frames) {
					continue; // reported by the example before
				}
				g_song = lc.song;
				ss::g_settle_loads = lc.loads;
				shim.after_enter = scene_mode(lc.mode);
				diff::FrozenSide legacy{*frames};
				const diff::Case c{.name = name + " (root view)", .steps = lc.c.steps};
				expect(diff::report(c, diff::run(c, legacy, shim))).to_equal(std::string{});
			}
		}
		ss::g_digest_leds = false;
		g_playing = false;
		g_rig = nullptr;
	});

	it("comes back from each kind of clip view in either layout with the session's scroll, layout and current clip as they were", _ {
		ss::g_settle_loads = false;
		ss::Rig rig;
		g_rig = &rig;
		g_song = ss::SongKind::EightClips;
		ss::LegacySide legacy{enter_legacy_view};
		ss::SceneSide scene{enter_legacy_view, legacy.popups()};
		const std::vector<Way> ways = back_ways();
		for (const Way& way : ways) {
			g_prepare = way.prepare;
			diff::Frame back[2];
			int i = 0;
			for (diff::Side* side : {static_cast<diff::Side*>(&legacy), static_cast<diff::Side*>(&scene)}) {
				side->enter();
				uint32_t at = diff::kFirstFrameMs;
				(void)side->frame(at);
				for (const diff::Step& step : way.steps.s) {
					side->feed(step, ++at);
					at += step.wait_ms;
					(void)side->frame(at);
				}
				at += 1;
				if (side == &legacy) {
					legacy.come_back();
				}
				else {
					scene.come_back();
				}
				back[i++] = side->frame(at + 1);
			}
			const std::string name = way.name;
			if (const char* out = std::getenv("SESSION_ORACLE_OUT"); out != nullptr && *out != '\0') {
				std::ofstream{std::filesystem::path{out} / diff::frozen_file_name("back " + name)}
				    << diff::frozen_encode({back[0]});
			}
			expect(name + " " + back[1].model).to_equal(name + " " + back[0].model);
			expect(name + "\n" + diff::describe_pads(back[1], {})).to_equal(name + "\n" + diff::describe_pads(back[0], {}));
			expect(name + "\n" + back[1].oled).to_equal(name + "\n" + back[0].oled);
			expect(back[0].model).to_contain("root=s anim=- ");
		}
		g_prepare = nullptr;
		g_rig = nullptr;
	});

	it("leaves the song menu's MIDI learn and macros as legacy does: the grid's mode and the layout as they were", _ {
		ss::g_settle_loads = false;
		ss::Rig rig;
		g_rig = &rig;
		g_song = ss::SongKind::EightClips;
		ss::LegacySide legacy{enter_legacy_view};
		ss::SceneSide scene{enter_legacy_view, legacy.popups()};
		const std::vector<Exit> exits = mode_exits();
		for (const Exit& e : exits) {
			legacy.after_enter = legacy_mode(e.mode);
			scene.after_enter = scene_mode(e.mode);
			diff::Frame last[2];
			int i = 0;
			for (diff::Side* side : {static_cast<diff::Side*>(&legacy), static_cast<diff::Side*>(&scene)}) {
				side->enter();
				uint32_t at = diff::kFirstFrameMs;
				for (const diff::Step& step : e.before.s) {
					side->feed(step, ++at);
					(void)side->frame(at);
				}
				(side == &legacy ? e.legacy_exit : e.scene_exit)();
				for (const diff::Step& step : e.after.s) {
					side->feed(step, ++at);
					(void)side->frame(at);
				}
				last[i++] = side->frame(++at);
			}
			const std::string name = e.name;
			if (const char* out = std::getenv("SESSION_ORACLE_OUT"); out != nullptr && *out != '\0') {
				std::ofstream{std::filesystem::path{out} / diff::frozen_file_name("exit " + name)}
				    << diff::frozen_encode({last[0]});
			}
			expect(name + " " + last[1].model).to_equal(name + " " + last[0].model);
			expect(name + "\n" + diff::describe_pads(last[1], {}))
			    .to_equal(name + "\n" + diff::describe_pads(last[0], {}));
		}
		g_rig = nullptr;
	});

	it("comes back from each kind of clip view in either layout as legacy's frozen frame has it", _ {
		ss::g_settle_loads = false;
		ss::Rig rig;
		g_rig = &rig;
		g_song = ss::SongKind::EightClips;
		deluge::ui::scenes::spec::PopupCapture popups;
		ss::SceneSide scene{enter_legacy_view, popups};
		for (const Way& way : back_ways()) {
			const std::string name = way.name;
			const std::optional<std::vector<diff::Frame>> frozen_back = frozen("back " + name);
			expect(frozen_back.has_value()).to_be_true(name + " is frozen");
			if (!frozen_back || frozen_back->empty()) {
				continue;
			}
			g_prepare = way.prepare;
			scene.enter();
			uint32_t at = diff::kFirstFrameMs;
			(void)scene.frame(at);
			for (const diff::Step& step : way.steps.s) {
				scene.feed(step, ++at);
				at += step.wait_ms;
				(void)scene.frame(at);
			}
			at += 1;
			scene.come_back();
			const diff::Frame back = scene.frame(at + 1);
			const diff::Frame& want = frozen_back->front();
			expect(name + " " + back.model).to_equal(name + " " + want.model);
			expect(name + "\n" + diff::describe_pads(back, {})).to_equal(name + "\n" + diff::describe_pads(want, {}));
			expect(name + "\n" + back.oled).to_equal(name + "\n" + want.oled);
		}
		g_prepare = nullptr;
		g_rig = nullptr;
	});

	it("leaves the song menu's MIDI learn and macros as legacy's frozen frame has it", _ {
		ss::g_settle_loads = false;
		ss::Rig rig;
		g_rig = &rig;
		g_song = ss::SongKind::EightClips;
		deluge::ui::scenes::spec::PopupCapture popups;
		ss::SceneSide scene{enter_legacy_view, popups};
		for (const Exit& e : mode_exits()) {
			const std::string name = e.name;
			const std::optional<std::vector<diff::Frame>> frozen_exit = frozen("exit " + name);
			expect(frozen_exit.has_value()).to_be_true(name + " is frozen");
			if (!frozen_exit || frozen_exit->empty()) {
				continue;
			}
			scene.after_enter = scene_mode(e.mode);
			scene.enter();
			uint32_t at = diff::kFirstFrameMs;
			for (const diff::Step& step : e.before.s) {
				scene.feed(step, ++at);
				(void)scene.frame(at);
			}
			e.scene_exit();
			for (const diff::Step& step : e.after.s) {
				scene.feed(step, ++at);
				(void)scene.frame(at);
			}
			const diff::Frame last = scene.frame(++at);
			const diff::Frame& want = frozen_exit->front();
			expect(name + " " + last.model).to_equal(name + " " + want.model);
			expect(name + "\n" + diff::describe_pads(last, {})).to_equal(name + "\n" + diff::describe_pads(want, {}));
		}
		scene.after_enter = nullptr;
		g_rig = nullptr;
	});

	it("reaches the grid layout on both sides when SESSION is held and SELECT turned", _ {
		ss::g_settle_loads = false;
		ss::Rig rig;
		g_rig = &rig;
		g_song = ss::SongKind::EightClips;
		ss::LegacySide legacy{enter_legacy_view};
		ss::SceneSide scene{enter_legacy_view, legacy.popups()};
		const std::vector<diff::Step> to_grid = Steps{}.layout().s;
		for (diff::Side* side : {static_cast<diff::Side*>(&legacy), static_cast<diff::Side*>(&scene)}) {
			side->enter();
			uint32_t at = diff::kFirstFrameMs;
			for (const diff::Step& step : to_grid) {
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

	it("logs a status pad's launch while playing and its toggle while stopped", _ {
		ss::g_settle_loads = false;
		ss::Rig rig;
		g_rig = &rig;
		g_song = ss::SongKind::EightClips;
		ss::LegacySide legacy{enter_legacy_view};
		g_playing = false;
		legacy.enter();
		const diff::Frame stopped = legacy.frame(diff::kFirstFrameMs);
		legacy.feed(diff::Step::pad(16, 7, true), diff::kFirstFrameMs + 1);
		legacy.feed(diff::Step::pad(16, 7, false), diff::kFirstFrameMs + 2);
		const diff::Frame toggled = legacy.frame(diff::kFirstFrameMs + 2);
		// The pad's row is the eight-clip song's last clip, its audio clip.
		expect(stopped.model).to_contain(" 7aA----/0/0 ");
		expect(toggled.model).to_contain(" 7a-----/0/0 ");
		expect(diff::describe_pads(toggled, {})).not_().to_equal(diff::describe_pads(stopped, {}));

		g_playing = true;
		legacy.enter();
		(void)legacy.frame(diff::kFirstFrameMs);
		legacy.feed(diff::Step::pad(16, 7, true), diff::kFirstFrameMs + 1);
		legacy.feed(diff::Step::pad(16, 7, false), diff::kFirstFrameMs + 2);
		const diff::Frame armed = legacy.frame(diff::kFirstFrameMs + 2);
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
		ss::LegacySide legacy{enter_legacy_view};
		legacy.enter();
		const diff::Frame rest = legacy.frame(diff::kFirstFrameMs);
		legacy.feed(diff::Step::pad(17, 5, true), diff::kFirstFrameMs + 1);
		const diff::Frame pressed = legacy.frame(diff::kFirstFrameMs + 1);
		const diff::Frame held = legacy.frame(diff::kFirstFrameMs + 400);
		expect(pressed.popups).to_equal(rest.popups);
		expect(held.popups).to_equal(std::string{"popup Repeats: infinite\n"});
		g_rig = nullptr;
	});
});
// clang-format on

DELUGE_SPEC(session_differential_spec, session_differential)
