/// @file
/// @brief `PerformanceScene` against legacy `PerformanceView`'s frozen frames, case by case, through the differential
///        driver: on the scene's own shell, and through its root view on the firmware's shell.
///
/// Each case names the completeness-ledger row it closes (the ledger is kept beside the branch, not in the tree). The
/// frames, the layout files legacy wrote and its answers to outside writes and exits were recorded from the live view
/// before it was deleted (`tests/golden/ui/performance_oracle/`).

#include "board_layout.hpp"
#include "definitions_cxx.hpp"
#include "gui/ui/root_knobs.h"
#include "gui/ui/shell_guest_knobs.h"
#include "gui/ui/shell_host/host_ports.h"
#include "gui/ui/shell_host/knob_focus.h"
#include "gui/ui/shell_runtime.h"
#include "gui/ui/ui.h"
#include "gui/views/performance_root.h"
#include "hid/led/pad_leds.h"
#include "host/chains/params.h"
#include "model/song/song.h"
#include "plugin/types/param.h"
#include "processing/engines/audio_engine.h"
#include "support/arranger_rig.h"
#include "support/differential/differential.h"
#include "support/differential/frozen.h"
#include "support/performance_rig.h"
#include "support/preset_card.h"
#include "support/session_rig.h"
#include "ui/scenes/arranger/arranger_scene.h"
#include "ui/scenes/bind/ports/performance_layouts.h"
#include "ui/scenes/bind/ports/performance_root.h"
#include "ui/scenes/bind/ports/root_views.h"
#include "ui/scenes/performance/performance_scene.h"
#include "ui/scenes/performance/performance_state.h"
#include "ui/scenes/services/midi_learn.h"
#include "ui/scenes/services/mod_knobs.h"
#include "ui/shell/profile.h"
#include "ui/widgets/core/input.h"
#include "ui/widgets/core/led_frame.h"
#include "ui/widgets/grid/columns.h"

#include "gui/ui/shell_host/performance_layouts.h"
#include "gui/ui/shell_host/performance_root.h"
#include "gui/ui/shell_host_ui.h"
#include "gui/views/automation_root.h"
#include "model/drum/drum.h"
#include "model/instrument/kit.h"

#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <fstream>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "board_layout.hpp"
#include "definitions_cxx.hpp"
#include "host/chains/params.h"
#include "plugin/types/param.h"
#include "ui/scenes/bind/ports/performance_layouts.h"
#include "ui/scenes/bind/ports/performance_params.h"
#include "ui/scenes/bind/ports/performance_root.h"
#include "ui/scenes/bind/ports/ports.h"
#include "ui/scenes/bind/ports/root_views.h"
#include <cstdint>
#include <utility>

#include "cppspec.hpp"
#include "support/spec_main.h"

import deluge.ui.gfx.color;
import deluge.ui.gfx.palette;

using deluge::ui::gfx::Color;

namespace diff = deluge::ui::test::differential;
namespace perf = deluge::ui::test::performance;
using deluge::ui::shell::ButtonId;
using deluge::ui::widgets::core::EncoderRole;

namespace {

/// @brief A case and the completeness-ledger row it closes; open until that row's task ports it.
struct LedgerCase {
	diff::Case c;
	int ledger_row;
	bool ported = false;
	/// The session song the case plays over, for the session's sidebar; none for the synth song.
	std::optional<perf::Rig::SessionSong> song = std::nullopt;
	/// Whether the case plays over the arranged song, for the arranger's sidebar.
	bool arranged = false;
};

/// @brief Builds a case's steps as a parity script writes them.
struct Steps {
	std::vector<diff::Step> s;
	Steps& tap(ButtonId b) {
		s.push_back(diff::Step::press(b, true));
		s.push_back(diff::Step::press(b, false));
		return *this;
	}
	/// @brief @p held down, @p b tapped, @p held up.
	Steps& chord(ButtonId held, ButtonId b) {
		s.push_back(diff::Step::press(held, true));
		tap(b);
		s.push_back(diff::Step::press(held, false));
		return *this;
	}
	Steps& pad(uint8_t x, uint8_t y) {
		s.push_back(diff::Step::pad(x, y, true));
		s.push_back(diff::Step::pad(x, y, false));
		return *this;
	}
	/// @brief @p b released (a press made before the case, as the KEYBOARD press that opened the view).
	Steps& up(ButtonId b) {
		s.push_back(diff::Step::press(b, false));
		return *this;
	}
	Steps& down(uint8_t x, uint8_t y) {
		s.push_back(diff::Step::pad(x, y, true));
		return *this;
	}
	Steps& up(uint8_t x, uint8_t y) {
		s.push_back(diff::Step::pad(x, y, false));
		return *this;
	}
	Steps& turn(EncoderRole role, int8_t detents) {
		s.push_back(diff::Step::turn(role, detents));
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
	/// @brief A pad pressed and still held @p ms later.
	Steps& wait_down(uint8_t x, uint8_t y, uint16_t ms) {
		s.push_back(diff::Step::pad(x, y, true).then_wait(ms));
		return *this;
	}
	/// @brief The last step followed by @p ms with nothing pressed; a wait needs a step before it.
	Steps& wait(uint16_t ms) {
		if (s.empty()) {
			std::fprintf(stderr, "Steps::wait: no step to wait after\n");
			std::abort();
		}
		s.back() = s.back().then_wait(ms);
		return *this;
	}
};

/// @brief A column's param id, or 0 for none: comparable with `to_equal`.
uint32_t id_of(const std::optional<deluge::plugin::ParamId>& param) {
	return param ? param->value : 0;
}

/// @brief The main pads of @p f, as text: the sidebar is left out (an editing mode greys it, and legacy fades that in).
std::string main_pads(const diff::Frame& f) {
	static constexpr char kHex[] = "0123456789abcdef";
	std::string out;
	for (size_t y = 0; y < diff::Mask::kRows; ++y) {
		for (size_t x = 0; x < 16; ++x) {
			for (const uint8_t v : {f.pads[y][x].r, f.pads[y][x].g, f.pads[y][x].b}) {
				out += kHex[v >> 4];
				out += kHex[v & 0xF];
			}
			out += ' ';
		}
		out += '\n';
	}
	return out;
}

/// @brief Pad (@p x, @p y) of @p f as hex.
std::string main_pads_of(const diff::Frame& f, size_t x, size_t y) {
	const diff::Frame::Rgb& c = f.pads[y][x];
	return std::format("{:02x}{:02x}{:02x}", c.r, c.g, c.b);
}

/// @brief The differences from the frozen frames the runs show for a named reason, each passed over as it is met.
///
/// An undo's "Undo" console line, through the root view: legacy's display drew it, outside the frozen frames; the shell
/// shows the notices now, as main's one display does, until the line times out. The scene's own shell shows no notices.
constexpr auto kNamed = std::to_array<diff::NamedDifference>({
    {.run = "undo", .step = 3, .field = "oled", .lingers = true},
    {.run = "undo_held", .step = 2, .field = "oled", .lingers = true},
    {.run = "undo_two", .step = 5, .field = "oled", .lingers = true},
});

/// @brief Not a D-row: a case whose screen the examples pin instead, legacy's having been drawn where the frozen
///        frames never read it.
constexpr uint16_t kScreenFromExamples = 0xFFFF;

/// @brief The screen legacy's arranger drew with track row @p y's audition pad held on the arranged song: the frozen
///        arranger oracle's `audition_<y>_(stopped)` frame after the press.
std::string arranger_held_oled(int y) {
	const std::optional<std::string> text =
	    diff::read_file(std::filesystem::path{GOLDEN_ROOT} / "ui" / "arranger_oracle"
	                    / diff::frozen_file_name(std::format("audition_{}_(stopped)", y)));
	const std::optional<std::vector<diff::Frame>> frames = text ? diff::frozen_decode(*text) : std::nullopt;
	return frames && frames->size() > 1 ? (*frames)[1].oled : std::string{"not frozen"};
}

/// @brief The rig every case runs on.
perf::Rig* g_rig = nullptr;

/// @brief A fresh song for the scene's side.
void reseed_song() {
	g_rig->reseed();
}

/// @brief The sidebar is the session's, drawn through the scene's port as legacy draws it; on the scene's own shell its
///        second column is left out (one of its pads reaches the frame one unit of blue apart, 005aa6 against 005aa5,
///        and the session's scroll moves which). Through the root view (the shim side) it is compared: legacy's pad
///        driver settles it.
diff::Mask sidebar_open() {
	diff::Mask m;
	for (size_t y = 0; y < diff::Mask::kRows; ++y) {
		m.mask_pad(17, y, 0);
	}
	return m;
}

/// @brief The session's sidebar cases: the sidebar's second column as `sidebar_open`, and the main pads' top row, where
///        the session's launch playhead counts down a queued launch: legacy hands those squares to the pads beside its
///        image (`PadLEDs` tick squares), so its frozen frames never carry them, and the scene draws them into its own.
diff::Mask session_sidebar() {
	diff::Mask m = sidebar_open();
	for (size_t x = 0; x < 16; ++x) {
		m.mask_pad(x, 7, 0);
	}
	return m;
}

/// @brief The sidebar under an editing mode's greyout, on the scene's own shell: legacy fades it in over
///        `kGreyoutSpeed` and that shell greys it at once; through the root view the pad driver ramps it, and it is
///        compared there.
diff::Mask greyed_sidebar() {
	diff::Mask m;
	for (size_t y = 0; y < diff::Mask::kRows; ++y) {
		m.mask_pad(16, y, 0);
		m.mask_pad(17, y, 0);
	}
	return m;
}

/// @brief BACK out of an editing mode, where legacy redraws no pad (its `closeUI` on the root returns first); the
///        sidebar is greyed until then too.
diff::Mask stale_after_back() {
	diff::Mask m;
	for (size_t x = 0; x < diff::Mask::kColumns; ++x) {
		for (size_t y = 0; y < diff::Mask::kRows; ++y) {
			m.mask_pad(x, y, 235);
		}
	}
	return m;
}

/// @brief The sidebar, and column @p x (an undone press's column follows the song, not its earlier press).
diff::Mask undone_column(size_t x) {
	diff::Mask m = sidebar_open();
	for (size_t y = 0; y < diff::Mask::kRows; ++y) {
		m.mask_pad(x, y, 233);
	}
	return m;
}

std::vector<LedgerCase> cases() {
	std::vector<LedgerCase> out;
	// Rows 1, 2, 4: the view as it opens.
	out.push_back({{.name = "opened", .steps = {}, .mask = sidebar_open()}, 1, true});
	// Row 5 (and 2, 4, 7): every column at three values, as `p23` presses them.
	for (uint8_t x = 0; x < 16; ++x) {
		out.push_back({{.name = "columns_" + std::to_string(x),
		                .steps = Steps{}.pad(x, 0).pad(x, 4).pad(x, 7).s,
		                .mask = sidebar_open()},
		               5,
		               true});
	}
	out.push_back(
	    {{.name = "two_pads", .steps = Steps{}.down(0, 3).down(0, 5).up(0, 5).up(0, 3).s, .mask = sidebar_open()},
		 5,
		 true});
	out.push_back(
	    {{.name = "stutter", .steps = Steps{}.down(15, 3).up(15, 3).pad(15, 6).s, .mask = sidebar_open()}, 6, true});
	out.push_back({{.name = "held_turn",
	                .steps = Steps{}.down(0, 4).turn(EncoderRole::Select, 3).up(0, 4).s,
	                .mask = sidebar_open()},
	               8,
	               true});
	out.push_back({{.name = "modes",
	                .steps = Steps{}
	                             .chord(ButtonId::Shift, ButtonId::Keyboard)
	                             .pad(0, 3)
	                             .turn(EncoderRole::Select, 3)
	                             .chord(ButtonId::Shift, ButtonId::Keyboard)
	                             .pad(2, 0)
	                             .turn(EncoderRole::Select, 1)
	                             .chord(ButtonId::Shift, ButtonId::Keyboard)
	                             .s,
	                .mask = greyed_sidebar()},
	               9,
	               true});
	out.push_back({{.name = "save",
	                .steps = Steps{}
	                             .chord(ButtonId::Shift, ButtonId::Keyboard)
	                             .pad(0, 3)
	                             .turn(EncoderRole::Select, 4)
	                             .chord(ButtonId::Save, ButtonId::Keyboard)
	                             .s,
	                .mask = greyed_sidebar()},
	               10,
	               true});
	out.push_back({{.name = "mode_back",
	                .steps = Steps{}.chord(ButtonId::Shift, ButtonId::Keyboard).tap(ButtonId::Back).s,
	                .mask = stale_after_back()},
	               9,
	               true});
	out.push_back({{.name = "undo",
	                .steps = Steps{}.pad(0, 4).tap(ButtonId::Back).chord(ButtonId::Shift, ButtonId::Back).s,
	                .mask = undone_column(0)},
	               11,
	               true});
	out.push_back(
	    {{.name = "undo_two", .steps = Steps{}.pad(1, 4).pad(2, 4).tap(ButtonId::Back).s, .mask = undone_column(2)},
		 11,
		 true});
	out.push_back(
	    {{.name = "undo_held", .steps = Steps{}.down(0, 4).tap(ButtonId::Back).up(0, 4).s, .mask = undone_column(0)},
		 11,
		 true});
	// Row S96: the session's sidebar under the view, the eight-clip song in each layout, stopped and playing.
	for (const bool playing : {false, true}) {
		const std::string run = playing ? "_playing" : "";
		const perf::Rig::SessionSong rows{.playing = playing};
		const perf::Rig::SessionSong grid{.grid = true, .playing = playing};
		// X or RECORD held over a sidebar pad, and a section pad's held repeats, are not in the frozen frames: the root
		// view's route froze legacy's session seeing neither the chord nor its own deferred timer. The example after
		// these takes them through the view, and `session_differential_spec` holds legacy's session to them.
		auto side = [&](std::string name, Steps steps, perf::Rig::SessionSong song) {
			out.push_back({{.name = "session_" + name + run, .steps = std::move(steps.s), .mask = session_sidebar()},
			               96,
			               true,
			               song});
		};
		// Playing, a launch these taps queue counts down on the screen, which legacy's graphics routine painted into
		// the image after the view's render and its frozen frames, redrawn from the render, never carry: the example
		// after these takes the countdown.
		if (!playing) {
			side("status_tap", Steps{}.pad(16, 7).pad(16, 6), rows);
			side("section_tap", Steps{}.pad(17, 6).pad(17, 2), rows);
		}
		side("status_shift", Steps{}.hold(ButtonId::Shift).pad(16, 5).release(ButtonId::Shift), rows);
		side("select_turn", Steps{}.turn(EncoderRole::Select, 1).turn(EncoderRole::Select, 1), rows);
		side("vertical_turn", Steps{}.turn(EncoderRole::Vertical, -1).turn(EncoderRole::Vertical, 1), rows);
		side("grid_section", Steps{}.pad(16, 6).wait_down(16, 5, 400).up(16, 5), grid);
		side("grid_vertical", Steps{}.turn(EncoderRole::Vertical, 1).turn(EncoderRole::Vertical, -1), grid);
		side("grid_jump", Steps{}.pad(17, 7), grid);
	}
	// Row 68: the arranger's sidebar under the view, over the arranged song (rows 0 to 5 its six tracks, 6 and 7
	// empty): its status pads (a mute, a mute with a track's audition held, RECORD's arming view and an arm), its
	// audition pads, the select and vertical turns (a held track moved with the rows), and the VU meter (level and
	// pan's button pressed again), which takes the sidebar and leaves its pads to do nothing. X held over a status pad
	// is not in the frozen frames: the root view's route froze legacy's arranger seeing no X hold. The example after
	// these takes it.
	// A held track's names are not in the frozen frames either: legacy drew them straight onto the panel, which the
	// root view's route never read. The cases holding an audition pad leave the OLED to the examples after these.
	auto arranger_side = [&](std::string name, Steps steps, bool track_held = false) {
		diff::Mask mask{};
		mask.oled_d_row = track_held ? kScreenFromExamples : 0;
		out.push_back(
		    {{.name = "arranger_" + name, .steps = std::move(steps.s), .mask = mask}, 68, true, std::nullopt, true});
	};
	arranger_side("opened", Steps{});
	arranger_side("status_mute", Steps{}.pad(16, 0).pad(16, 1).pad(16, 0));
	arranger_side("status_arm",
	              Steps{}.hold(ButtonId::Record).pad(16, 2).wait(300).pad(16, 3).release(ButtonId::Record).wait(300));
	arranger_side("audition", Steps{}.down(17, 1).up(17, 1).down(17, 4).down(17, 0).up(17, 0).up(17, 4), true);
	arranger_side("audition_mute", Steps{}.down(17, 1).pad(16, 0).pad(16, 1).up(17, 1), true);
	arranger_side("select_turn", Steps{}.turn(EncoderRole::Select, 1).turn(EncoderRole::Select, -1));
	arranger_side("vertical_turn", Steps{}.turn(EncoderRole::Vertical, 1).turn(EncoderRole::Vertical, -2).pad(16, 0));
	arranger_side("vertical_held", Steps{}.down(17, 1).turn(EncoderRole::Vertical, 1).up(17, 1), true);
	arranger_side("vu_meter",
	              Steps{}.tap(ButtonId::Mod0).tap(ButtonId::Mod0).pad(16, 0).pad(17, 1).tap(ButtonId::Mod0).pad(16, 0));
	out.push_back({{.name = "encoders",
	                .steps = Steps{}
	                             .turn(EncoderRole::Horizontal, 1)
	                             .turn(EncoderRole::Vertical, 1)
	                             .tap(ButtonId::XEnc)
	                             .tap(ButtonId::YEnc)
	                             .s,
	                .mask = sidebar_open()},
	               14,
	               true});
	return out;
}

} // namespace

/// @brief Where legacy's frozen answers are (`tests/golden/README.md`): recorded from the live `PerformanceView`
///        before it was deleted, with `PERFORMANCE_ORACLE_OUT` set (the recording form is in history).
std::filesystem::path oracle_dir() {
	return std::filesystem::path{GOLDEN_ROOT} / "ui" / "performance_oracle";
}

/// @brief The frozen frames for @p name, or none when there is no such file or it does not decode.
std::optional<std::vector<diff::Frame>> frozen(std::string_view name) {
	const std::optional<std::string> text = diff::read_file(oracle_dir() / diff::frozen_file_name(name));
	return text ? diff::frozen_decode(*text) : std::nullopt;
}

/// @brief Legacy's frozen one-frame answer @p name.
diff::Frame legacy_answer(std::string_view name) {
	const std::optional<std::vector<diff::Frame>> frames = frozen(name);
	return frames && !frames->empty() ? frames->front() : diff::Frame{.model = "not frozen: " + std::string{name}};
}

// clang-format off
describe performance_differential("scenes/performance PerformanceScene against PerformanceView's frozen frames", $ {
	it("holds a frozen file for every case, one frame before the steps and one after each", _ {
		for (const LedgerCase& lc : cases()) {
			const std::optional<std::vector<diff::Frame>> frames = frozen(lc.c.name);
			expect(frames.has_value()).to_be_true(lc.c.name + " is frozen");
			if (frames) {
				expect(frames->size()).to_equal(lc.c.steps.size() + 1);
			}
			expect(lc.ledger_row).to_be_greater_than(0);
		}
	});

	it("agrees with legacy's frozen frames on every case, on the scene's own shell and through the root view", _ {
		perf::Rig rig;
		g_rig = &rig;
		for (const LedgerCase& lc : cases()) {
			rig.session_song = lc.song;
			rig.arranged = lc.arranged;
			// `PERFORMANCE_ORACLE_OUT` freezes a case with no file yet from the view as it stands, through its root view
			// on the firmware's shell (its timer and graphics routine run): how the session's sidebar cases were frozen
			// from legacy's session drawing and taking the sidebar under the view.
			if (const char* out = std::getenv("PERFORMANCE_ORACLE_OUT"); out != nullptr && !frozen(lc.c.name)) {
				perf::ShimSide recorder{reseed_song, rig.popups};
				std::ofstream{std::filesystem::path{out} / diff::frozen_file_name(lc.c.name)}
				    << diff::frozen_encode(diff::record(lc.c, recorder));
				continue;
			}
			std::optional<std::vector<diff::Frame>> frames = frozen(lc.c.name);
			if (!frames) {
				continue; // reported above
			}
			// A held track's moves are an undo step (TRACK_EDIT, 33) where legacy cleared the history: from the turn
			// on, legacy's frames read the step kept. Each frame must still hold legacy's text, so a frozen frame that
			// moves shows. P5-5 2b.
			if (lc.c.name == "arranger_vertical_held") {
				for (std::size_t at = 2; at < frames->size(); ++at) {
					std::string& model = (*frames)[at].model;
					const std::size_t found = model.find("undo=0 last=-");
					expect(found).not_().to_equal(std::string::npos);
					if (found != std::string::npos) {
						model.replace(found, std::string_view{"undo=0 last=-"}.size(), "undo=1 last=33");
					}
				}
			}
			// The grid jump leaves for the session, a root the scene's own shell cannot show (it stays on the performance
			// view's last frame): its way out is compared through the root view below, as the device takes it. The VU
			// meter is the firmware's knobs' own (their focus, their mode popups), which the scene's own shell's knobs
			// do not reach: it is compared through the root view too.
			if (!lc.c.name.starts_with("session_grid_jump") && lc.c.name != "arranger_vu_meter") {
				diff::FrozenSide legacy{*frames};
				perf::SceneSide scene{reseed_song, rig.popups};
				expect(diff::report(lc.c, diff::run(lc.c, legacy, scene))).to_equal(std::string{});
			}
			{
				// The greyout's fade, which the scene's own shell leaves out (D-row 0), is compared here, where the frames
				// go through the pad driver; the sidebar's second column stays out (`sidebar_open`: a section pad one
				// unit of blue apart).
				diff::Case c = lc.c;
				if (c.mask.pads_d_row == 0 && !lc.song && !lc.arranged) {
					c.mask = sidebar_open();
				}
				diff::FrozenSide legacy{*frames};
				perf::ShimSide shim{reseed_song, rig.popups};
				expect(diff::report_named(c, diff::run_named(c, legacy, shim, kNamed))).to_equal(std::string{});
			}
		}
		rig.session_song.reset();
		rig.arranged = false;
		g_rig = nullptr;
	});
});

// clang-format off
describe performance_session_sidebar("scenes/performance the session's sidebar under PerformanceScene", $ {
	it("takes the session's sidebar as the session does: X held solos, a held section pad edits its repeats, LEARN held offers the clip, a queued launch counts down", _ {
		perf::Rig rig;
		g_rig = &rig;
		auto frames = [&](perf::Rig::SessionSong song, const Steps& steps) {
			rig.session_song = song;
			perf::SceneSide side{reseed_song, rig.popups};
			return diff::record(diff::Case{.name = "sidebar", .steps = steps.s}, side);
		};
		const perf::Rig::SessionSong stopped{};
		const perf::Rig::SessionSong playing{.playing = true};

		// X held over a status pad solos its clip (the kit clip on row 4), as `session_differential_spec`'s status_solo.
		const auto solo = frames(stopped, Steps{}.hold(ButtonId::XEnc).down(16, 4));
		expect(solo.back().model).to_contain(" 4k--S--/0/1 ");

		// A section pad held past its hold time opens the repeats editor; SELECT turns the count.
		const auto repeats = frames(stopped, Steps{}.wait_down(17, 5, 400).turn(EncoderRole::Select, 2));
		expect(repeats[1].popups).to_contain("Repeats: infinite");
		expect(repeats[2].popups).to_contain("Repeats: 2");

		// Playing, a status tap queues a launch, whose countdown the view shows as the session's did under it.
		const auto launch = frames(playing, Steps{}.pad(16, 7));
		expect(launch.back().model).not_().to_contain("queued=0 ");
		// Its screen is the countdown, drawn over the view's own as legacy's graphics routine drew it.
		expect(launch.back().oled).not_().to_equal(launch.front().oled);

		// LEARN held: a status pad offers its clip's launch to MIDI learn.
		rig.session_song = stopped;
		perf::SceneSide side{reseed_song, rig.popups};
		side.enter();
		uint32_t at = diff::kFirstFrameMs;
		(void)side.frame(at);
		side.feed(diff::Step::press(ButtonId::Learn, true), ++at);
		side.feed(diff::Step::pad(16, 7, true), ++at);
		(void)side.frame(++at);
		expect(static_cast<int>(side.learn().pressed().kind))
		    .to_equal(static_cast<int>(deluge::ui::scenes::services::LearnKind::CLIP));
		side.feed(diff::Step::pad(16, 7, false), ++at);
		side.feed(diff::Step::press(ButtonId::Learn, false), ++at);

		rig.session_song.reset();
		g_rig = nullptr;
	});
});
// clang-format off
describe performance_arranger_sidebar("scenes/performance the arranger's sidebar under PerformanceScene", $ {
	it("solos a track from its status pad with X held, as the arranger's X hold does, and auditions nothing meanwhile", _ {
		perf::Rig rig;
		g_rig = &rig;
		rig.arranged = true;
		const Steps steps =
		    Steps{}.hold(ButtonId::XEnc).pad(16, 1).down(17, 2).up(17, 2).release(ButtonId::XEnc).pad(16, 0);
		const auto check = [&](const std::vector<diff::Frame>& frames) {
			// The kit (row 1) solos; the MIDI track's audition pad lights nothing; with X let go, the synth mutes.
			expect(frames[2].model).to_contain("[1 t2 k 'KIT000' -S--:");
			expect(frames[2].model).to_contain("[0 t1 s 'SYNT001' ----:");
			expect(main_pads_of(frames[4], 17, 2)).to_equal(std::string{"000000"});
			expect(frames.back().model).to_contain("[0 t1 s 'SYNT001' M---:");
		};
		{
			perf::SceneSide side{reseed_song, rig.popups};
			check(diff::record(diff::Case{.name = "sidebar", .steps = steps.s}, side));
		}
		{
			perf::ShimSide side{reseed_song, rig.popups};
			check(diff::record(diff::Case{.name = "sidebar", .steps = steps.s}, side));
		}
		rig.arranged = false;
		g_rig = nullptr;
	});

	it("draws a held track's audition pad unpressed while X is held over it, and pressed again when X is let go", _ {
		perf::Rig rig;
		g_rig = &rig;
		rig.arranged = true;
		const Steps steps = Steps{}.down(17, 1).hold(ButtonId::XEnc).release(ButtonId::XEnc).up(17, 1);
		const auto check = [&](const std::vector<diff::Frame>& frames) {
			const std::string held = main_pads_of(frames[1], 17, 1);
			expect(held).not_().to_equal(std::string{"000000"});
			expect(main_pads_of(frames[2], 17, 1)).to_equal(std::string{"000000"});
			expect(main_pads_of(frames[3], 17, 1)).to_equal(held);
			expect(main_pads_of(frames[4], 17, 1)).to_equal(std::string{"000000"});
		};
		{
			perf::SceneSide side{reseed_song, rig.popups};
			check(diff::record(diff::Case{.name = "sidebar", .steps = steps.s}, side));
		}
		{
			perf::ShimSide side{reseed_song, rig.popups};
			check(diff::record(diff::Case{.name = "sidebar", .steps = steps.s}, side));
		}
		rig.arranged = false;
		g_rig = nullptr;
	});

	it("shows a held track's names and blinks its type until it is let go or the view draws its whole screen", _ {
		perf::Rig rig;
		g_rig = &rig;
		rig.arranged = true;
		namespace ss = deluge::ui::test::session;
		const auto led = [](ButtonId b) { return std::format("b{}", static_cast<int>(b)); };
		perf::ShimSide side{reseed_song, rig.popups};
		side.enter();
		uint32_t ms = diff::kFirstFrameMs;
		const auto leds = [&] {
			ss::g_digest_shell_blinks = true;
			const std::string out = ss::legacy_leds();
			ss::g_digest_shell_blinks = false;
			return out;
		};
		const diff::Frame opened = side.frame(ms);
		const std::string opened_leds = leds();
		expect(opened_leds).to_contain(led(ButtonId::Keyboard) + " ");
		// The kit's pad: its names as legacy's arranger drew them for that hold, KIT blinking, KEYBOARD out.
		side.feed(diff::Step::pad(17, 1, true), ++ms);
		const diff::Frame kit = side.frame(ms);
		expect(kit.oled).to_equal(arranger_held_oled(1));
		expect(leds()).to_contain(led(ButtonId::Kit) + "* ");
		expect(leds()).not_().to_contain(led(ButtonId::Keyboard) + " ");
		// The synth's pad pressed over it: the synth's names, SYNTH blinking.
		side.feed(diff::Step::pad(17, 0, true), ++ms);
		const diff::Frame synth = side.frame(ms);
		expect(synth.oled).to_equal(arranger_held_oled(0));
		expect(leds()).to_contain(led(ButtonId::Synth) + "* ");
		expect(leds()).not_().to_contain(led(ButtonId::Kit) + "* ");
		// Let go: the view's own screen and LEDs.
		side.feed(diff::Step::pad(17, 0, false), ++ms);
		side.feed(diff::Step::pad(17, 1, false), ++ms);
		expect(side.frame(ms).oled).to_equal(opened.oled);
		expect(leds()).to_equal(opened_leds);
		// Held again, the view's whole-screen draw ends the names, the hold and its blink kept.
		side.feed(diff::Step::pad(17, 1, true), ++ms);
		(void)side.frame(ms);
		renderUIsForOled();
		::doAnyPendingOLEDRendering();
		expect(side.frame(++ms).oled).to_equal(opened.oled);
		expect(leds()).to_contain(led(ButtonId::Kit) + "* ");
		side.feed(diff::Step::pad(17, 1, false), ++ms);
		(void)side.frame(ms);
		// The MIDI track's: its names, MIDI blinking; the audio track's: its names, no type blinking, KEYBOARD out.
		side.feed(diff::Step::pad(17, 2, true), ++ms);
		expect(side.frame(ms).oled).to_equal(arranger_held_oled(2));
		expect(leds()).to_contain(led(ButtonId::Midi) + "* ");
		side.feed(diff::Step::pad(17, 2, false), ++ms);
		side.feed(diff::Step::pad(17, 4, true), ++ms);
		expect(side.frame(ms).oled).to_equal(arranger_held_oled(4));
		for (const ButtonId b : {ButtonId::Synth, ButtonId::Kit, ButtonId::Midi, ButtonId::Cv, ButtonId::Keyboard}) {
			expect(leds()).not_().to_contain(led(b) + " ");
			expect(leds()).not_().to_contain(led(b) + "* ");
		}
		side.feed(diff::Step::pad(17, 4, false), ++ms);
		(void)side.frame(ms);
		rig.arranged = false;
		g_rig = nullptr;
	});

	it("gives the screen to whichever was drawn last, a held track's names or an FX display, as main does", _ {
		perf::Rig rig;
		g_rig = &rig;
		rig.arranged = true;
		uint32_t ms = diff::kFirstFrameMs;
		const auto knob = [&](perf::ShimSide& side) {
			performanceView.modEncoderAction(0, 1);
			return side.frame(++ms);
		};
		// A column held past the hold time and let go: its FX display stays, with no column pressed.
		const auto column = [&](perf::ShimSide& side) {
			side.feed(diff::Step::pad(0, 4, true), ++ms);
			(void)side.frame(ms);
			ms += 600;
			side.feed(diff::Step::pad(0, 4, false), ms);
			return side.frame(ms);
		};
		const auto hold = [&](perf::ShimSide& side, uint8_t y) {
			side.feed(diff::Step::pad(17, y, true), ++ms);
			return side.frame(ms);
		};
		{
			// Names, then a column (the knobs are on the held track: it writes and draws nothing), then a knob turn with
			// no FX display up: the names stay; another track's pad draws its names.
			perf::ShimSide side{reseed_song, rig.popups};
			side.enter();
			(void)side.frame(ms);
			expect(hold(side, 1).oled).to_equal(arranger_held_oled(1));
			const diff::Frame after_column = column(side);
			expect(after_column.oled).to_equal(arranger_held_oled(1));
			expect(after_column.model).to_contain("undo=0 ");
			expect(knob(side).oled).to_equal(arranger_held_oled(1));
			expect(hold(side, 0).oled).to_equal(arranger_held_oled(0));
			side.feed(diff::Step::pad(17, 0, false), ++ms);
			side.feed(diff::Step::pad(17, 1, false), ++ms);
		}
		{
			// An FX display, then names over it, then a knob turn: the view's own display over both.
			perf::ShimSide side{reseed_song, rig.popups};
			side.enter();
			const diff::Frame opened = side.frame(ms);
			const diff::Frame fx = column(side);
			expect(fx.oled).not_().to_equal(opened.oled);
			expect(hold(side, 1).oled).to_equal(arranger_held_oled(1));
			expect(knob(side).oled).to_equal(opened.oled);
			side.feed(diff::Step::pad(17, 1, false), ++ms);
		}
		{
			// The same over the audio track, whose knobs move the song's chain params: the turn's write asks the view
			// first (`performanceViewShowsParam`), which draws its own display over the FX display and the names.
			perf::ShimSide side{reseed_song, rig.popups};
			side.enter();
			const diff::Frame opened = side.frame(ms);
			(void)column(side);
			expect(hold(side, 4).oled).to_equal(arranger_held_oled(4));
			expect(knob(side).oled).to_equal(opened.oled);
			side.feed(diff::Step::pad(17, 4, false), ++ms);
		}
		{
			// A column held from before a track's hold and let go while it is held: the knobs are on the track, so the
			// release writes nothing and the column's press stays the last one, as main's does.
			perf::ShimSide side{reseed_song, rig.popups};
			side.enter();
			(void)side.frame(ms);
			side.feed(diff::Step::pad(0, 4, true), ++ms);
			(void)side.frame(ms);
			(void)hold(side, 1);
			ms += 600;
			side.feed(diff::Step::pad(0, 4, false), ms);
			(void)side.frame(ms);
			expect(deluge::ui::scenes::performance::performance_scene().state().last_press.active).to_equal(true);
			side.feed(diff::Step::pad(17, 1, false), ++ms);
		}
		{
			// An FX display, then names over it, then the pad let go: the release's whole-screen draw shows the view's
			// own display, the FX display gone with the names.
			perf::ShimSide side{reseed_song, rig.popups};
			side.enter();
			const diff::Frame opened = side.frame(ms);
			(void)column(side);
			(void)hold(side, 1);
			side.feed(diff::Step::pad(17, 1, false), ++ms);
			expect(side.frame(ms).oled).to_equal(opened.oled);
		}
		rig.arranged = false;
		g_rig = nullptr;
	});

	it("draws the VU meter into the sidebar it sends, as legacy's sidebar render drew it", _ {
		perf::Rig rig;
		g_rig = &rig;
		rig.arranged = true;
		perf::ShimSide side{reseed_song, rig.popups};
		side.enter();
		uint32_t ms = diff::kFirstFrameMs;
		(void)side.frame(ms);
		side.feed(diff::Step::press(ButtonId::Mod0, true), ++ms);
		side.feed(diff::Step::press(ButtonId::Mod0, false), ++ms);
		side.feed(diff::Step::press(ButtonId::Mod0, true), ++ms);
		side.feed(diff::Step::press(ButtonId::Mod0, false), ++ms);
		(void)side.frame(++ms);
		AudioEngine::approxRMSLevel.l = 14.5f;
		AudioEngine::approxRMSLevel.r = 12.0f;
		// The meter for these levels: each sidebar column lit from the bottom to its level's row (the grid widget's).
		Color meter[kDisplayHeight][kDisplayWidth + kSideBarWidth]{};
		for (const auto& [x, level] : {std::pair{kDisplayWidth, AudioEngine::approxRMSLevel.l},
		                               std::pair{kDisplayWidth + 1, AudioEngine::approxRMSLevel.r}}) {
			const int32_t top = deluge::ui::widgets::grid::vu_max_row(level);
			for (int32_t y = 0; y < kDisplayHeight; y++) {
				meter[y][x] = top != deluge::ui::widgets::grid::kVuSilent && y <= top
				                   ? deluge::ui::widgets::grid::vu_row_colour(y)
				                   : deluge::ui::gfx::colors::black;
			}
		}
		performanceView.graphicsRoutine();
		// A turn repaints the whole frame: the meter is in it.
		side.feed(diff::Step::turn(EncoderRole::Select, 1), ++ms);
		const diff::Frame f = side.frame(ms);
		for (size_t y = 0; y < diff::Mask::kRows; ++y) {
			for (size_t x = 16; x < 18; ++x) {
				const Color c = PadLEDs::prepareColour(static_cast<int32_t>(x), static_cast<int32_t>(y), meter[y][x]);
				expect(main_pads_of(f, x, y)).to_equal(std::format("{:02x}{:02x}{:02x}", c.r, c.g, c.b));
			}
		}
		AudioEngine::approxRMSLevel.l = 0;
		AudioEngine::approxRMSLevel.r = 0;
		deluge::gui::ui::sharedModKnobs().set_vu_meter(false);
		rig.arranged = false;
		g_rig = nullptr;
	});

	it("lands a new track on an empty row's pad under the view, auditioned while the pad is down", _ {
		deluge::ui::scenes::spec::write_load_presets();
		perf::Rig rig;
		g_rig = &rig;
		rig.arranged = true;
		perf::ShimSide side{reseed_song, rig.popups};
		side.enter();
		uint32_t ms = diff::kFirstFrameMs;
		const diff::Frame opened = side.frame(ms);
		side.feed(diff::Step::pad(17, 6, true), ++ms);
		(void)side.frame(ms);
		deluge::ui::test::arranger::settle_loads();
		ms += 400;
		(void)side.frame(ms);
		// The landing is drawn at the frame after it.
		const diff::Frame landed = side.frame(ms += 50);
		// A seventh track, in the place the row stands for, its row's status pad lit and its audition pad pressed.
		expect(landed.model).to_contain("[6 t");
		expect(main_pads_of(landed, 16, 6)).not_().to_equal(std::string{"000000"});
		expect(main_pads_of(landed, 17, 6)).not_().to_equal(std::string{"000000"});
		expect(landed.oled).not_().to_equal(opened.oled);
		side.feed(diff::Step::pad(17, 6, false), ++ms);
		expect(main_pads_of(side.frame(ms), 17, 6)).to_equal(std::string{"000000"});
		rig.arranged = false;
		g_rig = nullptr;
	});

	it("blinks the type of a preset that lands after its track's pad was let go, KEYBOARD out, as the arranger does", _ {
		deluge::ui::scenes::spec::write_load_presets();
		perf::Rig rig;
		g_rig = &rig;
		rig.arranged = true;
		namespace ss = deluge::ui::test::session;
		const auto led = [](ButtonId b) { return std::format("b{}", static_cast<int>(b)); };
		perf::ShimSide side{reseed_song, rig.popups};
		side.enter();
		uint32_t ms = diff::kFirstFrameMs;
		(void)side.frame(ms);
		// The synth's preset stepped on SELECT, its pad let go before the new one lands.
		const auto land = [&] {
			side.feed(diff::Step::pad(17, 0, true), ++ms);
			side.feed(diff::Step::turn(EncoderRole::Select, 1), ++ms);
			side.feed(diff::Step::pad(17, 0, false), ++ms);
			(void)side.frame(ms);
			deluge::ui::test::arranger::settle_loads();
			(void)side.frame(ms += 400);
			(void)side.frame(ms += 50);
		};
		auto& arranger = deluge::ui::scenes::arranger::arranger_scene();
		land();
		ss::g_digest_shell_blinks = true;
		const std::string leds = ss::legacy_leds();
		ss::g_digest_shell_blinks = false;
		expect(leds).to_contain(led(ButtonId::Synth) + "* ");
		expect(leds).not_().to_contain(led(ButtonId::Keyboard) + " ");
		// The blink the view itself declares, not only the one the preset's load lit.
		expect(deluge::gui::ui::shellRuntime().shell().led_blinking(
		           static_cast<deluge::ui::widgets::core::LedId>(ButtonId::Synth)))
		    .to_equal(true);
		// Left, the blink goes with the view.
		expect(arranger.type_leds_under_performance().blinking.has_value()).to_equal(true);
		arranger.performance_left();
		expect(arranger.type_leds_under_performance().blinking.has_value()).to_equal(false);
		// Opened again, the view's focus sets its LEDs: no type blinks.
		land();
		expect(arranger.type_leds_under_performance().blinking.has_value()).to_equal(true);
		arranger.performance_entered();
		expect(arranger.type_leds_under_performance().blinking.has_value()).to_equal(false);
		(void)side.frame(ms += 50);
		expect(deluge::gui::ui::shellRuntime().shell().led_blinking(
		           static_cast<deluge::ui::widgets::core::LedId>(ButtonId::Synth)))
		    .to_equal(false);
		rig.arranged = false;
		g_rig = nullptr;
	});

	it("ends a held track's hold when the view leaves for the automation view's arranger context, which could not end "
	   "it", _ {
		perf::Rig rig;
		g_rig = &rig;
		rig.arranged = true;
		perf::ShimSide side{reseed_song, rig.popups};
		side.enter();
		uint32_t ms = diff::kFirstFrameMs;
		(void)side.frame(ms);
		side.feed(diff::Step::pad(17, 1, true), ++ms);
		(void)side.frame(ms);
		expect(deluge::ui::scenes::arranger::arranger_scene().held_track().has_value()).to_equal(true);
		automation_context_from(deluge::ui::scenes::bind::AutomationEntry::From::ARRANGEMENT);
		side.feed(diff::Step::press(ButtonId::Keyboard, true), ++ms);
		side.feed(diff::Step::press(ButtonId::Keyboard, false), ++ms);
		(void)side.frame(ms);
		expect(static_cast<int>(getRootUI()->getUIType())).to_equal(static_cast<int>(UIType::AUTOMATION));
		expect(deluge::ui::scenes::arranger::arranger_scene().held_track().has_value()).to_equal(false);
		automation_context_from(deluge::ui::scenes::bind::AutomationEntry::From::CLIP);
		currentUIMode = UI_MODE_NONE;
		rig.arranged = false;
		g_rig = nullptr;
	});

	it("refuses CLIP while a track is held beneath, as main's arranger mode refuses it, the view's presses kept", _ {
		perf::Rig rig;
		g_rig = &rig;
		rig.arranged = true;
		perf::ShimSide side{reseed_song, rig.popups};
		side.enter();
		uint32_t ms = diff::kFirstFrameMs;
		(void)side.frame(ms);
		const auto perf_state = []() -> const auto& {
			return deluge::ui::scenes::performance::performance_scene().state();
		};
		// A column's press kept as the last one, then the kit's track held: CLIP releases nothing and goes nowhere.
		side.feed(diff::Step::pad(0, 4, true), ++ms);
		(void)side.frame(ms);
		side.feed(diff::Step::pad(17, 1, true), ++ms);
		(void)side.frame(ms);
		ms += 600;
		side.feed(diff::Step::pad(0, 4, false), ms);
		(void)side.frame(ms);
		expect(perf_state().last_press.active).to_equal(true);
		expect(deluge::gui::shell_host::performance_root().clip_may_leave()).to_equal(false);
		side.feed(diff::Step::press(ButtonId::Clip, true), ++ms);
		side.feed(diff::Step::press(ButtonId::Clip, false), ++ms);
		(void)side.frame(ms);
		expect(perf_state().last_press.active).to_equal(true);
		expect(static_cast<int>(getRootUI()->getUIType())).to_equal(static_cast<int>(UIType::PERFORMANCE));
		// Let go, CLIP may act again.
		side.feed(diff::Step::pad(17, 1, false), ++ms);
		(void)side.frame(ms);
		expect(deluge::gui::shell_host::performance_root().clip_may_leave()).to_equal(true);
		rig.arranged = false;
		g_rig = nullptr;
	});

	it("drops a new track's pending landing when the view is left, so a later landing takes no hold", _ {
		deluge::ui::scenes::spec::write_load_presets();
		perf::Rig rig;
		g_rig = &rig;
		rig.arranged = true;
		perf::ShimSide side{reseed_song, rig.popups};
		side.enter();
		uint32_t ms = diff::kFirstFrameMs;
		(void)side.frame(ms);
		auto& arranger = deluge::ui::scenes::arranger::arranger_scene();
		// The empty row's pad down makes a track that is still loading; the view is left before it lands.
		side.feed(diff::Step::pad(17, 6, true), ++ms);
		(void)side.frame(ms);
		arranger.performance_left();
		deluge::ui::test::arranger::settle_loads();
		(void)side.frame(ms += 400);
		(void)side.frame(ms += 50);
		expect(arranger.held_track().has_value()).to_equal(false);
		side.feed(diff::Step::pad(17, 6, false), ++ms);
		(void)side.frame(ms);
		rig.arranged = false;
		g_rig = nullptr;
	});

	it("opens with no track held: a hold a view without the scene left behind ends at the view's entry", _ {
		perf::Rig rig;
		g_rig = &rig;
		rig.arranged = true;
		perf::ShimSide side{reseed_song, rig.popups};
		side.enter();
		uint32_t ms = diff::kFirstFrameMs;
		(void)side.frame(ms);
		auto& arranger = deluge::ui::scenes::arranger::arranger_scene();
		const auto auditioning = [] {
			const auto* const kit = static_cast<const Kit*>(currentSong->getOutputFromIndex(1));
			bool any = false;
			for (int32_t i = 0; const Drum* drum = kit->drum_at(i); ++i) {
				any = any || drum->auditioned;
			}
			return std::format("{}", any);
		};
		side.feed(diff::Step::pad(17, 1, true), ++ms);
		(void)side.frame(ms);
		expect(arranger.held_track().has_value()).to_equal(true);
		expect("held: " + auditioning()).to_equal(std::string{"held: true"});
		arranger.performance_entered();
		expect(arranger.held_track().has_value()).to_equal(false);
		expect("entered: " + auditioning()).to_equal(std::string{"entered: false"});
		side.feed(diff::Step::pad(17, 1, false), ++ms);
		(void)side.frame(ms);
		currentUIMode = UI_MODE_NONE;
		rig.arranged = false;
		g_rig = nullptr;
	});

	it("decides the VU meter's showing as legacy's render does, and takes a fresh level while a clip is held for selection", _ {
		perf::Rig rig;
		g_rig = &rig;
		rig.arranged = true;
		perf::ShimSide side{reseed_song, rig.popups};
		side.enter();
		uint32_t ms = diff::kFirstFrameMs;
		(void)side.frame(ms);
		// Off: no meter.
		expect(deluge::gui::ui::root_knobs::vu_meter_shows()).to_equal(false);
		// MOD 0 pressed twice: the meter on, the knobs on level/pan.
		side.feed(diff::Step::press(ButtonId::Mod0, true), ++ms);
		side.feed(diff::Step::press(ButtonId::Mod0, false), ++ms);
		side.feed(diff::Step::press(ButtonId::Mod0, true), ++ms);
		side.feed(diff::Step::press(ButtonId::Mod0, false), ++ms);
		(void)side.frame(++ms);
		expect(deluge::gui::shell_host::knob_mode()).to_equal(0);
		expect(deluge::gui::ui::root_knobs::vu_meter_shows()).to_equal(true);
		// Another knob mode on the song's knobs: none.
		side.feed(diff::Step::press(ButtonId::Mod1, true), ++ms);
		side.feed(diff::Step::press(ButtonId::Mod1, false), ++ms);
		(void)side.frame(++ms);
		expect(deluge::gui::shell_host::knob_mode()).to_equal(1);
		expect(deluge::gui::ui::root_knobs::vu_meter_shows()).to_equal(false);
		side.feed(diff::Step::press(ButtonId::Mod0, true), ++ms);
		side.feed(diff::Step::press(ButtonId::Mod0, false), ++ms);
		(void)side.frame(++ms);
		expect(deluge::gui::ui::root_knobs::vu_meter_shows()).to_equal(true);
		// The graphics routine's level, one sample a frame.
		AudioEngine::approxRMSLevel.l = 14.5f;
		AudioEngine::approxRMSLevel.r = 12.0f;
		performanceView.graphicsRoutine();
		const auto left = [] {
			const std::optional<deluge::ui::scenes::bind::VuLevels> v =
			    deluge::gui::shell_host::performance_root().arranger_vu_meter();
			return v ? std::format("{}", v->left) : std::string{"none"};
		};
		expect(left()).to_equal(std::format("{}", 14.5f));
		// The synth's track held, its session clip the one for selection (the meter off the sidebar while it is
		// pressed, as main's pad guard has it, then back on the clip's knobs): the routine takes no level, and the
		// meter reads the level as it stands, not the one taken before.
		side.feed(diff::Step::press(ButtonId::Mod1, true), ++ms);
		side.feed(diff::Step::press(ButtonId::Mod1, false), ++ms);
		side.feed(diff::Step::pad(17, 0, true), ++ms);
		(void)side.frame(ms);
		expect(deluge::ui::scenes::arranger::arranger_scene().clip_for_selection().has_value()).to_equal(true);
		side.feed(diff::Step::press(ButtonId::Mod0, true), ++ms);
		side.feed(diff::Step::press(ButtonId::Mod0, false), ++ms);
		deluge::gui::ui::sharedModKnobs().set_vu_meter(true);
		(void)side.frame(++ms);
		expect(deluge::gui::ui::root_knobs::vu_meter_shows()).to_equal(true);
		AudioEngine::approxRMSLevel.l = 10.0f;
		performanceView.graphicsRoutine();
		expect(left()).to_equal(std::format("{}", 10.0f));
		side.feed(diff::Step::pad(17, 0, false), ++ms);
		(void)side.frame(ms);
		AudioEngine::approxRMSLevel.l = 0;
		AudioEngine::approxRMSLevel.r = 0;
		deluge::gui::ui::sharedModKnobs().set_vu_meter(false);
		rig.arranged = false;
		g_rig = nullptr;
	});

	it("steps a held track's preset on SELECT under the view: the new preset takes its row and hold, its names shown", _ {
		deluge::ui::scenes::spec::write_load_presets();
		perf::Rig rig;
		g_rig = &rig;
		rig.arranged = true;
		perf::ShimSide side{reseed_song, rig.popups};
		side.enter();
		uint32_t ms = diff::kFirstFrameMs;
		const diff::Frame opened = side.frame(ms);
		side.feed(diff::Step::pad(17, 0, true), ++ms);
		const diff::Frame held = side.frame(ms);
		side.feed(diff::Step::turn(EncoderRole::Select, 1), ++ms);
		(void)side.frame(ms);
		deluge::ui::test::arranger::settle_loads();
		ms += 400;
		(void)side.frame(ms);
		// The landing is drawn at the frame after it.
		const diff::Frame stepped = side.frame(ms += 50);
		expect(stepped.model).not_().to_contain("[0 t1 s 'SYNT001'");
		expect(stepped.model).to_contain("[0 t");
		expect(stepped.oled).not_().to_equal(held.oled);
		expect(stepped.oled).not_().to_equal(opened.oled);
		expect(main_pads_of(stepped, 17, 0)).to_equal(main_pads_of(held, 17, 0));
		side.feed(diff::Step::pad(17, 0, false), ++ms);
		expect(main_pads_of(side.frame(ms), 17, 0)).to_equal(std::string{"000000"});
		rig.arranged = false;
		g_rig = nullptr;
	});
});
// clang-format on

/// @brief A layout as the host's port carries it: every column on the low-pass filter, its rows a ramp, two columns on
///        other params and one latched.
deluge::ui::scenes::bind::PerformanceLayout host_layout() {
	namespace gp = deluge::host::chains::param;
	deluge::ui::scenes::bind::PerformanceLayout layout{};
	for (size_t x = 0; x < 16; x++) {
		layout.columns[x].param = gp::kLpfFrequency;
		for (size_t y = 0; y < 8; y++) {
			layout.columns[x].row_values[y] = static_cast<int32_t>(y * 10) - 40;
		}
	}
	layout.columns[2].param = gp::kReverbAmount;
	layout.columns[7].param = gp::kModFXDepth;
	layout.columns[1].held = true;
	layout.columns[1].held_row = 6;
	layout.columns[1].previous_knob_pos = 12;
	return layout;
}

/// @brief The layout file legacy wrote with some columns moved, one emptied, rows edited and two presses latched.
std::string legacy_written_file() {
	return legacy_answer("layout_file_legacy_wrote").model;
}

/// @brief The layout file legacy wrote again after reading the host's file for `host_layout()`.
std::string legacy_rewrote_host_file() {
	return legacy_answer("layout_file_legacy_rewrote").model;
}

describe performance_layout_file(
    "the performance view's layout file, written and read by legacy and the host", $ {
	    it(
	        "reads what legacy writes: each column's param, its rows' values and its latched presses", _ {
		        namespace gp = deluge::host::chains::param;
		        std::string bytes = legacy_written_file();
		        const std::optional<deluge::ui::scenes::bind::PerformanceLayout> read =
		            deluge::gui::shell_host::performance_layout_from_xml(
		                std::span{reinterpret_cast<uint8_t*>(bytes.data()), bytes.size()});
		        expect(read.has_value()).to_be_true();
		        if (read) {
			        expect(id_of(read->columns[0].param)).to_equal(gp::kLpfFrequency.value);
			        expect(id_of(read->columns[3].param)).to_equal(gp::kModFXDepth.value);
			        expect(id_of(read->columns[6].param)).to_equal(gp::kTrebleFreq.value);
			        expect(id_of(read->columns[9].param)).to_equal(0u);
			        expect(read->columns[0].row_values[5]).to_equal(33);
			        expect(read->columns[2].row_values[1]).to_equal(-7);
			        expect(read->columns[0].held).to_be_true();
			        expect(read->columns[0].held_row).to_equal(std::optional<int8_t>{5});
			        expect(read->columns[0].previous_knob_pos).to_equal(std::optional<int32_t>{-20});
			        expect(read->columns[5].held).to_be_true();
			        expect(read->columns[5].held_row).to_equal(std::optional<int8_t>{2});
			        expect(read->columns[5].previous_knob_pos).to_equal(std::optional<int32_t>{40});
			        expect(read->columns[1].held).to_be_false();
		        }
	        });

	    it(
	        "writes back, byte for byte, the file legacy wrote", _ {
		        const std::string file = legacy_written_file();
		        std::string bytes = file; // the reader parses in place
		        const std::optional<deluge::ui::scenes::bind::PerformanceLayout> read =
		            deluge::gui::shell_host::performance_layout_from_xml(
		                std::span{reinterpret_cast<uint8_t*>(bytes.data()), bytes.size()});
		        expect(read.has_value()).to_be_true();
		        if (read) {
			        expect(deluge::gui::shell_host::performance_layout_to_xml(*read)).to_equal(file);
		        }
	        });

	    it(
	        "writes a file legacy reads back the same: legacy's own file for what it read is the host's, byte for byte",
	        _ {
		        expect(deluge::gui::shell_host::performance_layout_to_xml(host_layout()))
		            .to_equal(legacy_rewrote_host_file());
	        });

	    it(
	        "reads no layout from bytes that are not a layout file", _ {
		        std::string bytes = "not a layout";
		        expect(deluge::gui::shell_host::performance_layout_from_xml(
		                   std::span{reinterpret_cast<uint8_t*>(bytes.data()), bytes.size()})
				           .has_value())
		            .to_be_false();
	        });
    });

/// @brief What both sides showed after an outside write.
struct Both {
	bool legacy_shown;
	bool scene_shown;
	std::string legacy_oled;
	std::string scene_oled;
	std::string legacy_pads;
	std::string scene_pads;
};

describe performance_outside_writes(
    "an outside write to a param, and the menu's editing mode, against legacy's", $ {
	    /// After @p press, @p scene_act on the scene; its frame after compared with legacy's frozen answer @p name.
	    auto both = [](std::string_view name, const std::vector<diff::Step>& press, auto&& scene_act) {
		    const diff::Frame lf = legacy_answer(name);
		    perf::Rig rig;
		    g_rig = &rig;
		    perf::SceneSide scene{reseed_song, rig.popups};
		    scene.enter();
		    uint32_t ms = 0;
		    (void)scene.frame(ms);
		    for (const diff::Step& st : press) {
			    scene.feed(st, ++ms);
			    (void)scene.frame(ms);
		    }
		    const bool scene_shown = scene_act();
		    const diff::Frame sf = scene.frame(++ms);
		    g_rig = nullptr;
		    return Both{lf.model == "shown", scene_shown, lf.oled, sf.oled, main_pads(lf), main_pads(sf)};
	    };
	    namespace gp = deluge::host::chains::param;

	    it(
	        "shows the held column's param at the written value, and claims the write", _ {
		        const Both r = both("outside_held_param", Steps{}.down(0, 4).s, [] {
			        return deluge::ui::scenes::performance::performance_scene().showing_param(gp::kLpfFrequency, 20);
		        });
		        expect(r.scene_shown).to_equal(r.legacy_shown);
		        expect(r.scene_oled).to_equal(r.legacy_oled);
		        expect(r.scene_pads).to_equal(r.legacy_pads);
	        });

	    it(
	        "leaves the display and the write alone for a param the held column does not hold", _ {
		        const Both r = both("outside_other_param", Steps{}.down(0, 4).s, [] {
			        return deluge::ui::scenes::performance::performance_scene().showing_param(gp::kReverbAmount, 20);
		        });
		        expect(r.scene_shown).to_equal(r.legacy_shown);
		        expect(r.scene_oled).to_equal(r.legacy_oled);
		        expect(r.scene_pads).to_equal(r.legacy_pads);
	        });

	    it(
	        "brings the view's own display back when no column is held", _ {
		        const Both r = both("outside_no_press", Steps{}.pad(0, 4).s, [] {
			        return deluge::ui::scenes::performance::performance_scene().showing_param(gp::kLpfFrequency, 20);
		        });
		        expect(r.scene_shown).to_equal(r.legacy_shown);
		        expect(r.scene_oled).to_equal(r.legacy_oled);
		        expect(r.scene_pads).to_equal(r.legacy_pads);
	        });

	    it(
	        "takes value editing from the menu, the latched columns let go", _ {
		        const Both r = both("outside_value_editing", Steps{}.pad(0, 4).s, [] {
			        deluge::ui::scenes::performance::performance_scene().set_editing_mode(
			            deluge::ui::scenes::performance::EditingMode::Value);
			        return false;
		        });
		        expect(r.scene_shown).to_equal(r.legacy_shown);
		        expect(r.scene_oled).to_equal(r.legacy_oled);
		        expect(r.scene_pads).to_equal(r.legacy_pads);
	        });

	    it(
	        "takes param editing from the menu, the columns kept", _ {
		        const Both r = both("outside_param_editing", Steps{}.pad(0, 4).s, [] {
			        deluge::ui::scenes::performance::performance_scene().set_editing_mode(
			            deluge::ui::scenes::performance::EditingMode::Param);
			        return false;
		        });
		        expect(r.scene_shown).to_equal(r.legacy_shown);
		        expect(r.scene_oled).to_equal(r.legacy_oled);
		        expect(r.scene_pads).to_equal(r.legacy_pads);
	        });
    });
/// @brief Where an exit left each side: the root's type, whether a menu is over it, whether a stutter is still on, and
///        whether the view's editing mode is still on.
struct Exit {
	int legacy_root;
	int shim_root;
	bool legacy_menu;
	bool shim_menu;
	bool legacy_stutter;
	bool shim_stutter;
	bool legacy_editing;
	bool shim_editing;
};

/// @brief Play @p steps (the last at @p last_ms) into legacy's view seated as the root and into the scene's root view,
///        @p setup run on each side's fresh song first (@p peek: the view opened by a KEYBOARD press at its entry).
template <typename Setup>
Exit exit_through(std::string_view name, const std::vector<diff::Step>& steps, Setup&& setup, bool peek = false,
                  uint32_t last_ms = 0) {
	Exit out{};
	perf::Rig rig;
	g_rig = &rig;
	const diff::Frame answer = legacy_answer(name);
	int root = -1;
	int menu = 0;
	int stutter = 0;
	int editing = 0;
	(void)std::sscanf(answer.model.c_str(), "root=%d menu=%d stutter=%d editing=%d", &root, &menu, &stutter, &editing);
	out.legacy_root = root;
	out.legacy_menu = menu != 0;
	out.legacy_stutter = stutter != 0;
	out.legacy_editing = editing != 0;
	{
		perf::ShimSide shim{reseed_song, rig.popups};
		shim.enter();
		setup();
		auto& scene = deluge::ui::scenes::performance::performance_scene();
		if (peek) {
			scene.keyboard_peek_from(deluge::gui::ui::shellRuntime().nowMs());
		}
		uint32_t ms = 0;
		for (size_t i = 0; i < steps.size(); ++i) {
			ms = i + 1 == steps.size() && last_ms != 0 ? last_ms : ms + 1;
			shim.feed(steps[i], ms);
			(void)shim.frame(ms);
		}
		out.shim_root = static_cast<int>(getRootUI()->getUIType());
		out.shim_menu = getCurrentUI() == &shellHostUI;
		out.shim_stutter = isUIModeActive(UI_MODE_STUTTERING);
		out.shim_editing = scene.state().mode != deluge::ui::scenes::performance::EditingMode::Off;
		currentUIMode = UI_MODE_NONE;
	}
	g_rig = nullptr;
	return out;
}

/// @brief The song came from the arranger (its automation view off, or on).
void from_arranger() {
	currentSong->persistentView.lastClipInstanceEnteredStartPos = 0;
	automation_context_from(deluge::ui::scenes::bind::AutomationEntry::From::CLIP);
}
void from_arranger_automation() {
	currentSong->persistentView.lastClipInstanceEnteredStartPos = 0;
	automation_context_from(deluge::ui::scenes::bind::AutomationEntry::From::ARRANGEMENT);
}
void from_session() {
}

describe performance_exits(
    "the view's exits, through the root view, against legacy's", $ {
	    it(
	        "goes back to the session on KEYBOARD", _ {
		        const Exit e = exit_through("exit_keyboard_session", Steps{}.tap(ButtonId::Keyboard).s, from_session);
		        expect(e.shim_root).to_equal(e.legacy_root);
		        expect(e.shim_root).to_equal(static_cast<int>(UIType::SESSION));
	        });

	    it(
	        "goes back to the arranger on KEYBOARD when the song came from it", _ {
		        const Exit e = exit_through("exit_keyboard_arranger", Steps{}.tap(ButtonId::Keyboard).s, from_arranger);
		        expect(e.shim_root).to_equal(e.legacy_root);
		        expect(e.shim_root).to_equal(static_cast<int>(UIType::ARRANGER));
	        });

	    it(
	        "goes back to the arranger's automation view on KEYBOARD when the song came from it", _ {
		        const Exit e = exit_through("exit_keyboard_automation", Steps{}.tap(ButtonId::Keyboard).s,
				                            from_arranger_automation);
		        automation_context_from(deluge::ui::scenes::bind::AutomationEntry::From::CLIP);
		        expect(e.shim_root).to_equal(e.legacy_root);
		        expect(e.shim_root).to_equal(static_cast<int>(UIType::AUTOMATION));
	        });

	    it(
	        "goes back when the KEYBOARD press that opened it is released after the hold time (the peek)", _ {
		        const Exit e =
		            exit_through("exit_peek_after_hold", Steps{}.up(ButtonId::Keyboard).s, from_session, true, 2000);
		        expect(e.shim_root).to_equal(e.legacy_root);
		        expect(e.shim_root).to_equal(static_cast<int>(UIType::SESSION));
	        });

	    it(
	        "stays when the KEYBOARD press that opened it is released at once", _ {
		        const Exit e =
		            exit_through("exit_peek_before_hold", Steps{}.up(ButtonId::Keyboard).s, from_session, true, 1);
		        expect(e.shim_root).to_equal(e.legacy_root);
		        expect(e.shim_root).to_equal(static_cast<int>(UIType::PERFORMANCE));
	        });

	    it(
	        "leaves its editing mode off when it goes", _ {
		        const Exit e = exit_through(
		            "exit_editing_off", Steps{}.chord(ButtonId::Shift, ButtonId::Keyboard).tap(ButtonId::Keyboard).s,
		            from_session);
		        expect(e.shim_root).to_equal(e.legacy_root);
		        expect(e.shim_editing).to_equal(e.legacy_editing);
	        });

	    it(
	        "opens the current clip on CLIP, as legacy does", _ {
		        const Exit e = exit_through("exit_clip", Steps{}.tap(ButtonId::Clip).s, from_session);
		        expect(e.shim_root).to_equal(e.legacy_root);
	        });

	    it(
	        "releases a held stutter on CLIP", _ {
		        const Exit e =
		            exit_through("exit_stutter_clip", Steps{}.down(15, 3).tap(ButtonId::Clip).s, from_session);
		        expect(e.shim_stutter).to_equal(e.legacy_stutter);
		        expect(e.shim_stutter).to_be_false();
		        expect(e.shim_root).to_equal(e.legacy_root);
	        });

	    it(
	        "opens the song's menu on SELECT", _ {
		        const Exit e = exit_through("exit_select_menu", Steps{}.tap(ButtonId::SelectEnc).s, from_session);
		        expect(e.shim_menu).to_equal(e.legacy_menu);
		        expect(e.shim_menu).to_be_true();
	        });
    });
/// @brief The scene's own shell from a fresh visit, fed step by step, each step followed by its frame.
struct Played {
	perf::SceneSide& scene;
	uint32_t ms = diff::kFirstFrameMs;
	explicit Played(perf::SceneSide& side) : scene(side) {
		scene.enter();
		(void)scene.frame(ms);
	}
	void steps(const std::vector<diff::Step>& steps) {
		for (const diff::Step& st : steps) {
			scene.feed(st, ++ms);
			(void)scene.frame(ms);
		}
	}
	/// @brief A write to the song's @p param that is not the view's own and not an undo (a gold knob's), its own step.
	void outside_write(deluge::plugin::ParamId param, int32_t knob_pos) {
		(void)deluge::gui::shell_host::host_ports().performance->set_knob_pos(param, knob_pos);
		deluge::gui::shell_host::host_ports().performance->close_step(); // the knob's turn ends its own step
		(void)scene.frame(++ms);
	}
};

describe performance_undo_follows(
    "an undo's re-derived columns, which legacy's frames cannot show", $ {
	    namespace gp = deluge::host::chains::param;

	    it(
	        "lets a column an undo re-derived go when its lit row is tapped", _ {
		        perf::Rig rig;
		        g_rig = &rig;
		        perf::SceneSide side{reseed_song, rig.popups};
		        auto& scene = deluge::ui::scenes::performance::performance_scene();
		        Played p{side};
		        p.steps(Steps{}.pad(0, 3).tap(ButtonId::Back).s); // row 3 latched, then undone
		        // The column follows the song onto the row its value is on (the low-pass frequency's default, row 7),
				// latched.
		        const std::optional<int8_t> lit = scene.state().press[0].row;
		        expect(lit).to_equal(std::optional<int8_t>{7});
		        expect(scene.state().press[0].latched).to_be_true();
		        if (lit) {
			        p.steps(Steps{}.pad(0, static_cast<uint8_t>(*lit)).s);
			        expect(scene.state().press[0].row.has_value()).to_be_false();
		        }
		        g_rig = nullptr;
	        });

	    it(
	        "lights a column again when a redo brings back the press an undo left on no row", _ {
		        perf::Rig rig;
		        g_rig = &rig;
		        perf::SceneSide side{reseed_song, rig.popups};
		        auto& scene = deluge::ui::scenes::performance::performance_scene();
		        Played p{side};
		        p.outside_write(gp::kLpfFrequency, 30);           // off every row, its own step
		        p.steps(Steps{}.pad(0, 3).tap(ButtonId::Back).s); // row 3 latched, then undone: back to 30, no row
		        expect(scene.state().press[0].row.has_value()).to_be_false();
		        p.steps(Steps{}.chord(ButtonId::Shift, ButtonId::Back).s); // the redo
		        expect(scene.state().press[0].row).to_equal(std::optional<int8_t>{3});
		        expect(scene.state().press[0].latched).to_be_true();
		        g_rig = nullptr;
	        });

	    it(
	        "keeps a latched column whose param a knob moved through an undo of another column", _ {
		        perf::Rig rig;
		        g_rig = &rig;
		        perf::SceneSide side{reseed_song, rig.popups};
		        auto& scene = deluge::ui::scenes::performance::performance_scene();
		        Played p{side};
		        p.steps(Steps{}.pad(0, 2).s);                     // the low-pass frequency latched on row 2
		        p.outside_write(gp::kLpfFrequency, 30);           // a gold knob moves it
		        p.steps(Steps{}.pad(1, 5).tap(ButtonId::Back).s); // another column latched, then undone
		        expect(scene.state().press[0].latched).to_be_true();
		        expect(scene.state().press[0].row).to_equal(std::optional<int8_t>{2});
		        g_rig = nullptr;
	        });
    });
// clang-format on

DELUGE_SPEC(performance_differential_spec, performance_differential, performance_layout_file,
            performance_outside_writes, performance_exits, performance_undo_follows, performance_session_sidebar,
            performance_arranger_sidebar)
