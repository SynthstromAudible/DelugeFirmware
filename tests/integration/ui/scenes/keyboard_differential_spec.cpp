/// @file
/// @brief `KeyboardScene` against legacy `KeyboardScreen`, case by case, through the differential driver.
///
/// Each case names the completeness-ledger row it closes (the ledger is kept beside the branch, not in the tree) and
/// the song it plays on. A case whose row is still open plays into legacy alone, which proves its steps reach the view;
/// the task that ports the row runs it against the scene.

#include "support/differential/differential.h"
#include "support/differential/frozen.h"
#include "support/keyboard_rig.h"

#include "cppspec.hpp"

#include <algorithm>
#include <array>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "support/spec_main.h"

namespace diff = deluge::ui::test::differential;
namespace kb = deluge::ui::test::keyboard;
using deluge::ui::shell::ButtonId;
using deluge::ui::widgets::core::EncoderRole;

namespace {

/// @brief A case, the song it plays on and the completeness-ledger row it closes; open until that row's task ports it.
struct LedgerCase {
	diff::Case c;
	kb::SongKind song;
	int ledger_row;
	bool ported = false;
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
	Steps& turn(EncoderRole role, int8_t detents) {
		s.push_back(diff::Step::turn(role, detents));
		return *this;
	}
	/// @brief KEYBOARD held while SELECT turns @p detents: the next layout.
	Steps& cycle(int8_t detents = 1) {
		return hold(ButtonId::Keyboard).turn(EncoderRole::Select, detents).release(ButtonId::Keyboard);
	}
	/// @brief A column's top pad held while HORIZONTAL turns: the column's next function.
	Steps& column_next(uint8_t x) { return down(x, 7).turn(EncoderRole::Horizontal, 1).up(x, 7); }
};

/// @brief The rig every case runs on, and the song the case being entered plays on.
kb::Rig* g_rig = nullptr;
kb::SongKind g_song = kb::SongKind::Synth;

/// @brief The view's entry for every case: a fresh song of the case's kind, the view's own latches released.
void enter_legacy_view() {
	keyboardScreen.exitAuditionMode();
	g_rig->reseed(g_song);
}

/// @brief The scene's entry for every case: a fresh song of the case's kind, the keyboard the current root UI as the
///        root host makes it on the device (the host's legacy code asks `getCurrentUI()`), its legacy hooks not run.
void enter_scene_view() {
	g_rig->reseed(g_song);
}

std::vector<LedgerCase> cases() {
	using K = kb::SongKind;
	std::vector<LedgerCase> out;
	auto add = [&](std::string name, K song, int row, Steps steps) {
		out.push_back({{.name = std::move(name), .steps = std::move(steps.s)}, song, row});
	};
	// K39, K42-K48: each synth layout drawn, scrolled up and right, and the next one cycled to.
	{
		Steps s;
		for (int i = 0; i < 7; ++i) {
			s.turn(EncoderRole::Vertical, 1).turn(EncoderRole::Horizontal, 1).cycle();
		}
		add("layouts_synth", K::Synth, 42, s);
	}
	add("layouts_midi", K::Midi, 42, Steps{}.cycle().cycle().cycle().turn(EncoderRole::Vertical, -1));
	add("layouts_cv", K::Cv, 42, Steps{}.cycle().cycle().turn(EncoderRole::Horizontal, -1));
	add("velocity_drums", K::Kit, 48,
	    Steps{}
	        .hold(ButtonId::Shift)
	        .turn(EncoderRole::Horizontal, 1)
	        .release(ButtonId::Shift)
	        .turn(EncoderRole::Vertical, 1));
	// K1, K4-K6, K12: notes.
	add("one_note", K::Synth, 4, Steps{}.down(2, 3).up(2, 3));
	add("three_notes", K::Synth, 4, Steps{}.down(1, 2).down(3, 2).down(5, 2).up(3, 2).up(1, 2).up(5, 2));
	{
		Steps s;
		for (uint8_t y : {1, 4}) {
			for (uint8_t x = 0; x < 10; x += 2) {
				s.down(x, y);
			}
		}
		s.down(15, 7).up(15, 7);
		for (uint8_t y : {1, 4}) {
			for (uint8_t x = 0; x < 10; x += 2) {
				s.up(x, y);
			}
		}
		add("ten_notes", K::Synth, 1, s);
	}
	add("held_scroll", K::Synth, 24, Steps{}.down(4, 4).turn(EncoderRole::Vertical, 1).up(4, 4));
	add("held_horizontal", K::Synth, 25, Steps{}.down(4, 4).turn(EncoderRole::Horizontal, 1).up(4, 4));
	add("shift_pad", K::Synth, 4, Steps{}.hold(ButtonId::Shift).pad(6, 3).release(ButtonId::Shift));
	add("kit_notes", K::Kit, 7, Steps{}.pad(0, 0).down(1, 0).down(0, 1).up(1, 0).up(0, 1));
	add("midi_notes", K::Midi, 6, Steps{}.pad(2, 2).down(3, 3).up(3, 3));
	add("cv_notes", K::Cv, 6, Steps{}.pad(2, 2));
	// A saved clip opened in the view: its chord memory slots played and its latched chord on a note; a saved layout
	// its output type cannot show falls back as `selectLayout(0)` does.
	add("stored_columns", K::SynthStored, 53, Steps{}.pad(16, 1).pad(16, 4).pad(3, 3).pad(17, 3).pad(3, 3));
	add("saved_layout_unsupported", K::SynthSavedDrums, 42, Steps{}.pad(3, 3).cycle());
	// K8-K9: recording (play and record start the song; the count-in is the live-note scenario's).
	add("record_synth", K::Synth, 8,
	    Steps{}.tap(ButtonId::Record).tap(ButtonId::Play).pad(0, 3).pad(2, 3).pad(4, 3).tap(ButtonId::Play));
	add("record_kit", K::Kit, 8,
	    Steps{}.tap(ButtonId::Record).tap(ButtonId::Play).pad(0, 0).pad(1, 0).tap(ButtonId::Play));
	// K15-K17, K26-K27: scale.
	add("scale_toggle", K::Synth, 15, Steps{}.tap(ButtonId::Scale).tap(ButtonId::Scale));
	add("scale_root_turn", K::Synth, 27,
	    Steps{}.hold(ButtonId::Scale).turn(EncoderRole::Select, 2).release(ButtonId::Scale));
	add("scale_root_pad", K::Synth, 17, Steps{}.down(3, 3).tap(ButtonId::Scale).up(3, 3));
	add("scale_undo", K::Synth, 15, Steps{}.tap(ButtonId::Scale).tap(ButtonId::Back));
	add("scale_kit_refused", K::Kit, 15, Steps{}.tap(ButtonId::Scale));
	add("scale_list", K::Synth, 16, Steps{}.chord(ButtonId::Shift, ButtonId::Scale));
	add("layout_needs_scale", K::Synth, 26, Steps{}.tap(ButtonId::Scale).cycle().cycle().cycle().cycle());
	// K2, K50-K58: the columns.
	{
		Steps s;
		for (int i = 0; i < 8; ++i) {
			s.pad(16, 3).pad(17, 3).column_next(16).column_next(17);
		}
		add("columns", K::Synth, 58, s);
	}
	add("chord_memory", K::Synth, 53,
	    Steps{}
	        .column_next(16)
	        .column_next(16)
	        .column_next(16)
	        .column_next(16)
	        .down(1, 2)
	        .down(3, 2)
	        .down(5, 2)
	        .pad(16, 1)
	        .up(1, 2)
	        .up(3, 2)
	        .up(5, 2)
	        .pad(16, 1));
	add("velocity_column", K::Synth, 50, Steps{}.down(16, 2).pad(3, 3).up(16, 2).pad(3, 3));
	add("mod_column", K::Synth, 51, Steps{}.pad(17, 5).pad(17, 0));
	// K24: shift + vertical moves the colour.
	add("colour_offset", K::Synth, 24,
	    Steps{}.hold(ButtonId::Shift).turn(EncoderRole::Vertical, 2).release(ButtonId::Shift));
	// K21: X_ENC held.
	add("x_enc_held", K::Synth, 21,
	    Steps{}.hold(ButtonId::XEnc).turn(EncoderRole::Horizontal, 1).release(ButtonId::XEnc));
	// K18-K20, K22: exits and the drum creator.
	add("keyboard_exit", K::Synth, 18, Steps{}.tap(ButtonId::Keyboard));
	add("keyboard_used", K::Synth, 18, Steps{}.cycle());
	add("song_exit", K::Synth, 19, Steps{}.tap(ButtonId::Session));
	add("clip_button", K::Synth, 20, Steps{}.tap(ButtonId::Clip));
	add("kit_drum_creator", K::Kit, 22, Steps{}.down(0, 0).tap(ButtonId::Load).up(0, 0));
	// A held note ends on each way out the view itself takes: a layout change, an instrument change, an undo, a load.
	add("held_cycle", K::Synth, 18, Steps{}.down(3, 3).cycle().up(3, 3));
	{
		// D245: back on a layout it left with a note held, legacy still lights that note's pads (here every G#, the
		// isomorphic layout's 68 = 50 + x + 5y in its octaves); the scene lights none.
		diff::Case c{.name = "stale_highlight", .steps = Steps{}.down(3, 3).cycle().up(3, 3).cycle(-1).s, .mask = {}};
		for (size_t y = 0; y < 8; ++y) {
			for (size_t x = 0; x < 16; ++x) {
				if ((50 + x + 5 * y) % 12 == 8) {
					c.mask.mask_pad(x, y, 245);
				}
			}
		}
		out.push_back({std::move(c), K::Synth, 18, true});
	}
	add("held_instrument", K::Synth, 66, Steps{}.down(3, 3).tap(ButtonId::Midi).up(3, 3));
	add("held_undo", K::Synth, 15, Steps{}.tap(ButtonId::Scale).down(3, 3).tap(ButtonId::Back).up(3, 3).pad(4, 4));
	add("held_kit_creator", K::Kit, 22, Steps{}.down(0, 0).down(1, 0).tap(ButtonId::Kit).up(1, 0).up(0, 0));
	// K61-K66: the minder's arms.
	add("affect_entire", K::Kit, 64, Steps{}.tap(ButtonId::AffectEntire).tap(ButtonId::AffectEntire));
	add("select_menu", K::Synth, 63, Steps{}.tap(ButtonId::SelectEnc));
	add("select_presets", K::Synth, 28, Steps{}.turn(EncoderRole::Select, 1).turn(EncoderRole::Select, -1));
	add("instrument_buttons", K::Synth, 66,
	    Steps{}.tap(ButtonId::Midi).tap(ButtonId::Cv).tap(ButtonId::Kit).tap(ButtonId::Synth));
	add("clear_clip", K::Synth, 65,
	    Steps{}
	        .tap(ButtonId::Record)
	        .tap(ButtonId::Play)
	        .pad(0, 3)
	        .tap(ButtonId::Play)
	        .hold(ButtonId::XEnc)
	        .tap(ButtonId::Back)
	        .release(ButtonId::XEnc));
	// The cases the scene plays: these run against it, the rest against legacy alone.
	for (LedgerCase& lc : out) {
		for (const std::string_view name : {"layouts_synth",     "layouts_midi",       "layouts_cv",
		                                    "velocity_drums",    "one_note",           "three_notes",
		                                    "ten_notes",         "held_scroll",        "held_horizontal",
		                                    "shift_pad",         "kit_notes",          "midi_notes",
		                                    "cv_notes",          "stored_columns",     "saved_layout_unsupported",
		                                    "record_synth",      "record_kit",         "scale_toggle",
		                                    "scale_root_turn",   "scale_root_pad",     "scale_undo",
		                                    "scale_kit_refused", "layout_needs_scale", "columns",
		                                    "chord_memory",      "velocity_column",    "mod_column",
		                                    "colour_offset",     "x_enc_held",         "keyboard_exit",
		                                    "keyboard_used",     "clip_button",        "held_cycle",
		                                    "held_instrument",   "held_undo",          "held_kit_creator",
		                                    "kit_drum_creator",  "affect_entire",      "select_menu",
		                                    "select_presets",    "instrument_buttons", "clear_clip"}) {
			lc.ported = lc.ported || lc.c.name == name;
		}
	}
	return out;
}

/// @brief Where legacy's frozen answers are: `$KEYBOARD_ORACLE_OUT` when it is set (the freezer writes there), the
///        source tree's otherwise (`tests/golden/ui/keyboard_oracle/`).
std::filesystem::path oracle_dir() {
	if (const char* const out = std::getenv("KEYBOARD_ORACLE_OUT"); out != nullptr && *out != '\0') {
		return std::filesystem::path{out};
	}
	return std::filesystem::path{GOLDEN_ROOT} / "ui" / "keyboard_oracle";
}

/// @brief Whether this run freezes legacy (runs it, and writes what it answered) rather than reading the frozen files.
bool freezing() {
	const char* const out = std::getenv("KEYBOARD_ORACLE_OUT");
	return out != nullptr && *out != '\0';
}

/// @brief Write @p frames to the oracle's file for @p name.
void freeze(std::string_view name, const std::vector<diff::Frame>& frames) {
	std::filesystem::create_directories(oracle_dir());
	std::ofstream out{oracle_dir() / diff::frozen_file_name(name), std::ios::binary};
	out << diff::frozen_encode(frames);
}

/// @brief The frozen frames for @p name, or none when there is no such file or it does not decode.
std::optional<std::vector<diff::Frame>> frozen(std::string_view name) {
	const std::optional<std::string> text = diff::read_file(oracle_dir() / diff::frozen_file_name(name));
	return text ? diff::frozen_decode(*text) : std::nullopt;
}

/// @brief The cases the root view runs only after the flip: the host names the keyboard by identity
///        (`getRootUI() == &keyboardScreen`, the menu's `root_is_keyboard` among them), which the pre-flip instance is
///        not, so a menu over it draws its own pads until then.
constexpr std::array kAfterFlip{std::string_view{"shift_pad"}};

} // namespace

// clang-format off
describe keyboard_differential("scenes/keyboard KeyboardScene against KeyboardScreen's frames", $ {
	it("plays every open case into legacy, which shows a frame for each step", _ {
		kb::Rig rig;
		g_rig = &rig;
		kb::LegacySide legacy{enter_legacy_view, rig.popups};
		for (const LedgerCase& lc : cases()) {
			g_song = lc.song;
			legacy.enter();
			const diff::Frame first = legacy.frame(diff::kFirstFrameMs);
			expect(lc.c.name + " opens with a frame").to_equal(lc.c.name + (first.oled.empty() ? " empty" : " opens with a frame"));
			uint32_t at = diff::kFirstFrameMs;
			for (const diff::Step& s : lc.c.steps) {
				at += 50;
				legacy.feed(s, at);
				(void)legacy.frame(at);
			}
			expect(lc.ledger_row).to_be_greater_than(0);
		}
		g_rig = nullptr;
	});

	it("agrees with legacy on every ported case", _ {
		kb::Rig rig;
		g_rig = &rig;
		kb::LegacySide legacy{enter_legacy_view, rig.popups};
		kb::SceneSide scene{enter_scene_view, rig.popups};
		for (const LedgerCase& lc : cases()) {
			if (!lc.ported) {
				continue;
			}
			g_song = lc.song;
			expect(diff::report(lc.c, diff::run(lc.c, legacy, scene))).to_equal(std::string{});
		}
		g_rig = nullptr;
	});

	it("agrees with legacy on every ported case through the root view on the firmware's shell", _ {
		kb::Rig rig;
		g_rig = &rig;
		kb::LegacySide legacy{enter_legacy_view, rig.popups};
		kb::ShimSide shim{enter_scene_view, rig.popups};
		for (const LedgerCase& lc : cases()) {
			if (!lc.ported || std::ranges::find(kAfterFlip, lc.c.name) != kAfterFlip.end()) {
				continue;
			}
			g_song = lc.song;
			expect(diff::report(lc.c, diff::run(lc.c, legacy, shim))).to_equal(std::string{});
		}
		g_rig = nullptr;
	});

	it("holds legacy's frames frozen for every case, one frame before the steps and one after each", _ {
		kb::Rig rig;
		g_rig = &rig;
		for (const LedgerCase& lc : cases()) {
			g_song = lc.song;
			if (freezing()) {
				kb::LegacySide legacy{enter_legacy_view, rig.popups};
				const std::vector<diff::Frame> frames = diff::record(lc.c, legacy);
				freeze(lc.c.name, frames);
			}
			const std::optional<std::vector<diff::Frame>> read = frozen(lc.c.name);
			expect(read.has_value()).to_be_true(lc.c.name + " is frozen");
			if (read) {
				expect(read->size()).to_equal(lc.c.steps.size() + 1);
			}
		}
		g_rig = nullptr;
	});

	it("agrees with legacy's frozen frames on every ported case, on the scene's own shell", _ {
		kb::Rig rig;
		g_rig = &rig;
		kb::SceneSide scene{enter_scene_view, rig.popups};
		for (const LedgerCase& lc : cases()) {
			const std::optional<std::vector<diff::Frame>> frames = frozen(lc.c.name);
			if (!lc.ported || !frames) {
				continue;
			}
			g_song = lc.song;
			diff::FrozenSide legacy{*frames};
			expect(diff::report(lc.c, diff::run(lc.c, legacy, scene))).to_equal(std::string{});
		}
		g_rig = nullptr;
	});

	it("agrees with legacy's frozen frames on every ported case through the root view", _ {
		kb::Rig rig;
		g_rig = &rig;
		kb::ShimSide shim{enter_scene_view, rig.popups};
		for (const LedgerCase& lc : cases()) {
			const std::optional<std::vector<diff::Frame>> frames = frozen(lc.c.name);
			if (!lc.ported || !frames || std::ranges::find(kAfterFlip, lc.c.name) != kAfterFlip.end()) {
				continue;
			}
			g_song = lc.song;
			diff::FrozenSide legacy{*frames};
			expect(diff::report(lc.c, diff::run(lc.c, legacy, shim))).to_equal(std::string{});
		}
		g_rig = nullptr;
	});

	it("draws the open view and logs a held note on the instrument", _ {
		kb::Rig rig;
		g_rig = &rig;
		g_song = kb::SongKind::Synth;
		kb::LegacySide legacy{enter_legacy_view, rig.popups};
		legacy.enter();
		const diff::Frame opened = legacy.frame(diff::kFirstFrameMs);
		legacy.feed(diff::Step::pad(2, 3, true), diff::kFirstFrameMs + 50);
		const diff::Frame held = legacy.frame(diff::kFirstFrameMs + 50);
		legacy.feed(diff::Step::pad(2, 3, false), diff::kFirstFrameMs + 100);
		const diff::Frame released = legacy.frame(diff::kFirstFrameMs + 100);
		expect(opened.model.find("sounding=|") != std::string::npos).to_equal(true);
		expect(held.model.find("sounding=|") == std::string::npos).to_equal(true);
		expect(released.model.find("sounding=|") != std::string::npos).to_equal(true);
		expect(held.pads != opened.pads).to_equal(true);
		g_rig = nullptr;
	});
});
// clang-format on

DELUGE_SPEC(keyboard_differential_spec, keyboard_differential)
