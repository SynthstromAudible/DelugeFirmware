#include "base/notify/dirty_set.h"
#include "libdeluge/board.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <optional>
#include <span>
#include <sstream>
#include <string>
#include <system_error>
#include <utility>

#include "support/test_paths.h"

#include "support/script_runner.h"

#include "cppspec.hpp"
#include "support/spec_main.h"

import deluge.ui.gfx.color;
import deluge.ui.gfx.oled.font;
import deluge.ui.gfx.oled.geometry;
import deluge.ui.widgets.core.input;
import deluge.ui.widgets.core.led_frame;
import deluge.ui.widgets.grid.frame;
import deluge.ui.widgets.oled.frame;
import deluge.ui.widgets.oled.text;
import deluge.ui.shell.profile;
import deluge.ui.shell.router;
import deluge.ui.shell.scene;

using deluge::ui::gfx::Color;
using namespace deluge::ui::shell;

namespace {

/// The kind `DemoScene` registers under: the first an application may use.
constexpr SceneKind kDemo = SceneKind::FirstApp;

/// The three colours `DemoScene` paints its diagonal with, one per pad; picked distinct in every
/// channel so a `.state` line cannot be confused with its neighbour.
constexpr Color kDemoColours[] = {Color{200, 0, 0}, Color{0, 180, 0}, Color{0, 0, 160}};

/// The colour a held pad is lit; white, so it cannot be mistaken for any of the three above.
constexpr Color kHeldColour{255, 255, 255};

/// The period `DemoScene` declares its `Record` blink at.
constexpr uint16_t kRecordBlinkMs = 500;

/// @brief The stand-in application scene: a title, a three-pad diagonal, the `Play` LED, and one
///        navigation gesture (`Clip` pushes another copy of itself, one argument higher).
///
/// One instance covers every stack entry -- the registry holds scene *singletons*, so a second
/// push re-enters this same object with a new `SceneId` -- which is exactly why `arg_` is set in
/// `on_enter` rather than assumed.
class DemoScene : public Scene {
public:
	SceneKind kind() const override { return kDemo; }

	bool on_enter(const SceneId& id) override {
		arg_ = id.arg;
		return true;
	}

	void render_oled(SurfaceRole role, deluge::ui::widgets::oled::OledFrame& frame) override {
		if (role != SurfaceRole::Main) {
			return;
		}
		const deluge::ui::gfx::oled::Rect b = frame.bounds();
		deluge::ui::widgets::oled::title(frame, "DEMO");
		// The two counters, on one line: `T` is the net `Select` detents `handle()` has seen, `M`
		// how many `Dirty::ClipContent` facts `on_model_changed` has. Drawn unconditionally, so an
		// unturned, unchanged scene still says `T0 M0` -- a counter that appeared only once it was
		// non-zero could not tell "nothing happened" from "the scene stopped drawing it".
		const std::string counters = "T" + std::to_string(turns_) + " M" + std::to_string(model_changes_);
		deluge::ui::widgets::oled::text(
		    frame, {0, b.h / 2, b.w, 10}, counters,
		    deluge::ui::widgets::oled::TextStyle{deluge::ui::gfx::oled::FontId::Apple7Padded,
			                                     deluge::ui::widgets::oled::Align::Centre});
		if (arg_ != 0) {
			const std::string n = std::to_string(static_cast<unsigned>(arg_));
			deluge::ui::widgets::oled::text(
			    frame, {0, b.h - 10, b.w, 10}, n,
			    deluge::ui::widgets::oled::TextStyle{deluge::ui::gfx::oled::FontId::Apple7Padded,
				                                     deluge::ui::widgets::oled::Align::Centre});
		}
	}

	void render_grid(deluge::ui::widgets::grid::GridFrame& frame) override {
		for (int32_t i = 0; i < 3; i++) {
			(void)frame.pad(i, i, kDemoColours[i]);
		}
		// The base scene's frame starts at the grid's origin, so its local coordinates are the
		// absolute ones a `UiEvent::Pad` carries -- nothing to translate here.
		if (held_pad_) {
			(void)frame.pad(held_pad_->first, held_pad_->second, kHeldColour);
		}
	}

	void leds(deluge::ui::widgets::core::LedFrame& frame) override {
		(void)frame.set(static_cast<deluge::ui::widgets::core::LedId>(ButtonId::Play),
		                deluge::ui::widgets::core::LedState{deluge::ui::widgets::core::LedState::Kind::On, 0, 0});
		// Blinking, not lit: the two are indistinguishable in the fake's `set_led` shadow (which
		// only sees the level `flush` resolved for this tick), so this is what pins that `.state`
		// reports the *declaration* -- the `.state` line `led <Name> blink <period>`.
		(void)frame.set(
		    static_cast<deluge::ui::widgets::core::LedId>(ButtonId::Record),
		    deluge::ui::widgets::core::LedState{deluge::ui::widgets::core::LedState::Kind::Blink, kRecordBlinkMs, 0});
	}

	Result handle(const UiEvent& event, const UiContext&) override {
		Result r;
		switch (event.kind) {
		case UiEvent::Kind::Button:
			if (event.button != ButtonId::Clip || !event.on) {
				return Result::unhandled();
			}
			r.handled = true;
			(void)r.actions.try_push_back(
			    Action{.kind = Action::Kind::Push, .id = SceneId{kDemo, static_cast<uint16_t>(arg_ + 1)}});
			return r;
		case UiEvent::Kind::Pad:
			// Read in `handle()`, never through a frame: reading an input while rendering claims it
			// (`ui/widgets/core/frame_context.cppm` rule 2), and this scene draws on both surfaces in a tick,
			// so a frame read would claim the same press twice. No `Repaint` needed -- an ordinary
			// pad event is routed by `pump_input` *before* the frame is built, so this tick's grid
			// already shows the change.
			if (event.on) {
				held_pad_ = std::pair<uint8_t, uint8_t>{event.x, event.y};
			}
			else {
				held_pad_.reset();
			}
			r.handled = true;
			return r;
		case UiEvent::Kind::Encoder:
			if (event.encoder != deluge::ui::widgets::core::EncoderRole::Select) {
				return Result::unhandled();
			}
			turns_ += event.delta;
			r.handled = true;
			// This scene owns no widget input, so the turn arrives here before the tick's render;
			// asking for the surface makes that render draw the moved count.
			(void)r.actions.try_push_back(Action{.kind = Action::Kind::Repaint, .surface = SurfaceRole::Main});
			return r;
		default:
			return Result::unhandled();
		}
	}

	void on_model_changed(const deluge::base::notify::DirtySet& dirty) override {
		if (!dirty.has(deluge::base::notify::Dirty::ClipContent)) {
			return;
		}
		model_changes_++;
		// `Dirty::ClipContent` invalidates the *grid* only (`Shell::apply_dirty`), so a counter
		// drawn on the OLED would go stale. `on_model_changed` cannot return an action, but the
		// grid does repaint this tick, which earns this scene an `after_render()` -- the shell's
		// own "ask for a surface on the next tick" path.
		oled_stale_ = true;
	}

	Result after_render() override {
		if (!oled_stale_) {
			return {};
		}
		oled_stale_ = false;
		Result r;
		(void)r.actions.try_push_back(Action{.kind = Action::Kind::Repaint, .surface = SurfaceRole::Main});
		return r;
	}

private:
	uint16_t arg_ = 0;
	int32_t turns_ = 0;
	uint32_t model_changes_ = 0;
	bool oled_stale_ = false;
	std::optional<std::pair<uint8_t, uint8_t>> held_pad_;
};

/// @brief The scene table both scripts run against: `DemoScene` in the one application slot.
///
/// Declared in construction order (the scene before the table that points at it, the table before
/// the registry that views it) for the same reason `tests/unit/ui/shell/tick_spec.cpp`'s `Rig` is.
struct DemoRegistry {
	DemoScene demo;
	std::array<Scene*, 18> table{};
	SceneRegistry reg{std::span<Scene* const>{table}};

	DemoRegistry() {
		table[static_cast<size_t>(kDemo)] = &demo;
		reg = SceneRegistry{std::span<Scene* const>{table}};
	}
	DemoRegistry(const DemoRegistry&) = delete;
	DemoRegistry& operator=(const DemoRegistry&) = delete;
};

/// @brief A board with a pad grid big enough (30 main + `deluge_profile()`'s 2 sidebar columns =
///        32, by 10 rows = 320 cells) to overflow `StateLines`'s 256-line capacity on pads alone,
///        for `"errors ... when a .state would need more than 256 lines"` below. 32 columns
///        is `gfx::grid::kMaxGridCols`'s own limit, so this is as wide as `FillScene` can paint;
///        320 > 256 with headroom to spare.
constexpr DelugeDisplayDesc kFillDisplays[] = {{128, 48, 5}};
constexpr uint8_t kFillCols = 30;
constexpr uint8_t kFillRows = 10;
constexpr DelugeBoard kFillBoard{"fill-test", kFillCols, kFillRows,     4,     9, 6, 0, 0, DELUGE_DISPLAY_OLED, 128,
                                 48,          1,         kFillDisplays, 44100, 2, 2};

/// @brief The one application kind for `kFillBoard`'s registry: paints every pad a distinct
///        non-black colour, so `state()`'s pad count is exactly the board's cell count.
constexpr SceneKind kFill = SceneKind::FirstApp;

/// @brief A scene whose only job is to light every single pad grid cell -- unlike `DemoScene`'s
///        3-pixel diagonal, this is enough pads on its own to overflow `StateLines` (I-1's spec).
class FillScene final : public Scene {
public:
	SceneKind kind() const override { return kFill; }

	void render_grid(deluge::ui::widgets::grid::GridFrame& frame) override {
		for (uint8_t y = 0; y < kFillRows; y++) {
			for (uint8_t x = 0; x < kFillCols + 2; x++) { // + the profile's 2 sidebar columns
				(void)frame.pad(x, y, Color{1, 1, 1});
			}
		}
	}

	Result handle(const UiEvent&, const UiContext&) override { return Result::unhandled(); }
};

/// @copydoc DemoRegistry
struct FillRegistry {
	FillScene fill;
	std::array<Scene*, 18> table{};
	SceneRegistry reg{std::span<Scene* const>{table}};

	FillRegistry() {
		table[static_cast<size_t>(kFill)] = &fill;
		reg = SceneRegistry{std::span<Scene* const>{table}};
	}
	FillRegistry(const FillRegistry&) = delete;
	FillRegistry& operator=(const FillRegistry&) = delete;
};

/// @brief A `DemoScene` twin that draws one extra OLED pixel -- it shows that two scene
///        tables that diverge produce different snapshots. Everything else is identical to `DemoScene`.
class DemoSceneExtraPixel final : public DemoScene {
public:
	void render_oled(SurfaceRole role, deluge::ui::widgets::oled::OledFrame& frame) override {
		DemoScene::render_oled(role, frame);
		if (role == SurfaceRole::Main) {
			frame.canvas.draw_pixel(0, 0);
		}
	}
};

/// @brief As `DemoRegistry`, but with `DemoSceneExtraPixel` in the one application slot.
struct DemoRegistryExtraPixel {
	DemoSceneExtraPixel demo;
	std::array<Scene*, 18> table{};
	SceneRegistry reg{std::span<Scene* const>{table}};

	DemoRegistryExtraPixel() {
		table[static_cast<size_t>(kDemo)] = &demo;
		reg = SceneRegistry{std::span<Scene* const>{table}};
	}
	DemoRegistryExtraPixel(const DemoRegistryExtraPixel&) = delete;
	DemoRegistryExtraPixel& operator=(const DemoRegistryExtraPixel&) = delete;
};

/// @brief The whole contents of \p path.
/// @param path File to read.
/// @return Its bytes, or an empty string if it could not be opened.
std::string read_text(const std::string& path) {
	std::ifstream in(path);
	std::stringstream ss;
	ss << in.rdbuf();
	return ss.str();
}

} // namespace

// clang-format off
describe shell_scripts("shell script harness (level 2)", $ {
	it("boots to a blank panel, because the shell puts nothing up of its own", _ {
		DemoRegistry r;
		// No `initial_scene`: the default boot path, `Shell::boot()`, which requests a repaint
		// everywhere and pushes nothing. The golden is the blank panel -- see the script.
		const uitest::RunResult result = uitest::expect_script_goldens(self, "boot", r.reg, Services{});
		expect(result.snapshots).to_equal(uint32_t(1));
	});

	it("navigates, shows a popup and lets it expire", _ {
		DemoRegistry r;
		uitest::RunOptions opts;
		opts.initial_scene = SceneId{kDemo, 0};
		const uitest::RunResult result = uitest::expect_script_goldens(self, "popup", r.reg, Services{}, opts);
		expect(result.snapshots).to_equal(uint32_t(4));
	});

	it("lowers pad, encoder and model steps", _ {
		DemoRegistry r;
		uitest::RunOptions opts;
		opts.initial_scene = SceneId{kDemo, 0};
		const uitest::RunResult result = uitest::expect_script_goldens(self, "input", r.reg, Services{}, opts);
		expect(result.snapshots).to_equal(uint32_t(6));

		// Explicit facts, read out of the run's own output rather than trusting the goldens: the
		// pad the script pressed is lit white while held and gone once released, and each counter
		// step redraws the OLED (so no two of the three counter frames are the same image).
		const std::string dir = (deluge::test::got_dir() / "shell/input/").string();
		const std::string idle = read_text(dir + "idle.state");
		expect(idle).not_().to_contain("pad 2 3");
		// The declared LED states, not the levels `flush` resolved: `Play` is steady, `Record`
		// blinks, and the fake's `set_led` shadow cannot tell those two apart.
		expect(idle).to_contain("led Play on\n");
		expect(idle).to_contain("led Record blink 500\n");
		expect(read_text(dir + "pad-held.state")).to_contain("pad 2 3 255 255 255");
		expect(read_text(dir + "pad-released.state")).to_equal(idle);

		const std::string before = read_text(dir + "idle.oled0.pbm");
		const std::string up = read_text(dir + "turn-up.oled0.pbm");
		const std::string down = read_text(dir + "turn-down.oled0.pbm");
		const std::string model = read_text(dir + "model-changed.oled0.pbm");
		expect(before.empty()).to_be_false();
		expect(up).not_().to_equal(before);   // T0 -> T1
		expect(down).not_().to_equal(up);     // T1 -> T-1
		expect(model).not_().to_equal(down);  // M0 -> M1
	});

	it("refuses an encoder step it would have to narrow", _ {
		DemoRegistry r;
		const std::string out = (deluge::test::got_dir() / "shell/encoder-overflow").string();
		std::error_code ec;
		std::filesystem::remove_all(out, ec);

		// 63 detents x 2 edges = 126, which fits an int8_t; 64 x 2 = 128, which does not -- and
		// would wrap to -128, silently reversing the turn.
		uitest::RunOptions opts;
		opts.initial_scene = SceneId{kDemo, 0};
		expect(uitest::run_script("0 encoder Select +63\n", r.reg, Services{}, out, opts).error.has_value())
		    .to_be_false();

		const uitest::RunResult result = uitest::run_script("0 encoder Select +64\n", r.reg, Services{}, out, opts);
		expect(result.error.has_value()).to_be_true();
		expect(result.error->line).to_equal(uint16_t(1));
		expect(std::string(result.error->message))
		    .to_equal(std::string("too many detents for one on_encoder_edges call"));
	});

	it("reports an unknown command's line and writes nothing", _ {
		DemoRegistry r;
		const std::string out = (deluge::test::got_dir() / "shell/frobnicate").string();
		std::error_code ec;
		std::filesystem::remove_all(out, ec);

		const uitest::RunResult result =
		    uitest::run_script("0 snapshot start\n10 frobnicate\n", r.reg, Services{}, out);

		expect(result.error.has_value()).to_be_true();
		expect(result.error->line).to_equal(uint16_t(2));
		expect(std::string(result.error->message)).to_equal(std::string("unknown command"));
		expect(result.snapshots).to_equal(uint32_t(0));
		// Nothing at all: the parse fails before the shell is ever built, so not even the step at
		// 0 ms runs.
		expect(std::filesystem::exists(out)).to_be_false();
	});

	it("reports an unknown button by its own script line", _ {
		DemoRegistry r;
		const std::string out = (deluge::test::got_dir() / "shell/unknown-button").string();
		std::error_code ec;
		std::filesystem::remove_all(out, ec);

		// A name the *parser* accepts (it has no board profile to check it against) and the runner
		// rejects, on the script's third line -- the comment and the blank line above it are not steps.
		const uitest::RunResult result = uitest::run_script("# a comment\n\n0 button Frobnicate down\n", r.reg,
		                                                    Services{}, out);

		expect(result.error.has_value()).to_be_true();
		expect(result.error->line).to_equal(uint16_t(3));
		expect(std::string(result.error->message)).to_equal(std::string("unknown button"));
	});

	it("rejects a pad step whose coordinate is off the grid (M-2)", _ {
		DemoRegistry r;
		const std::string out = (deluge::test::got_dir() / "shell/pad-off-grid").string();
		std::error_code ec;
		std::filesystem::remove_all(out, ec);

		// A negative x narrows to a large positive uint8_t if unchecked (`static_cast<uint8_t>(-1)
		// == 255`) -- exactly the silent-garbage-coordinate failure mode host_script.c's
		// validate_script already rejects at level 3.
		const uitest::RunResult neg = uitest::run_script("0 pad -1 0 down\n", r.reg, Services{}, out);
		expect(neg.error.has_value()).to_be_true();
		expect(neg.error->line).to_equal(uint16_t(1));
		expect(std::string(neg.error->message)).to_equal(std::string("pad coordinate off the grid"));

		// The Deluge board's grid is 16 main + 2 sidebar columns by 8 rows (kDelugeBoard); row 8
		// is one past the last valid row.
		const uitest::RunResult over = uitest::run_script("0 pad 0 8 down\n", r.reg, Services{}, out);
		expect(over.error.has_value()).to_be_true();
		expect(std::string(over.error->message)).to_equal(std::string("pad coordinate off the grid"));
	});

	it("sizes the surfaces from a board step", _ {
		DemoRegistry r;
		const std::string out = (deluge::test::got_dir() / "shell/board-step").string();
		std::error_code ec;
		std::filesystem::remove_all(out, ec);

		uitest::RunOptions opts;
		opts.initial_scene = SceneId{kDemo, 0};
		const uitest::RunResult result =
		    uitest::run_script("0 board 128x32+0\n0 snapshot only\n", r.reg, Services{}, out, opts);

		expect(result.error.has_value()).to_be_false();
		expect(result.snapshots).to_equal(uint32_t(1));
		std::ifstream in(out + "/only.oled0.pbm");
		std::string header;
		std::getline(in, header);
		std::string dims;
		std::getline(in, dims);
		expect(header).to_equal(std::string("P1"));
		expect(dims).to_equal(std::string("128 32"));
	});

	it("two-registry run: the same registry run twice produces identical trees", _ {
		// The two-registry run's "nothing changed" side: two independent
		// DemoRegistry instances (so the second run is not literally the same objects), same
		// script, same scene table shape -- the double-run diff must find no disagreement.
		DemoRegistry r1;
		DemoRegistry r2;
		uitest::RunOptions opts;
		opts.initial_scene = SceneId{kDemo, 0};
		opts.second_registry = &r2.reg;
		const uitest::RunResult result = uitest::expect_script_goldens(self, "popup", r1.reg, Services{}, opts);
		expect(result.snapshots).to_equal(uint32_t(4));
	});

	it("two-registry run: a registry that draws one extra pixel is caught, naming the .pbm", _ {
		// The other side: two registries that visibly disagree. Run both by hand (bypassing
		// expect_script_goldens, which would fail this very `it` block on the mismatch it exists
		// to detect) and assert on the diff helper directly.
		DemoRegistry good;
		DemoRegistryExtraPixel bad;
		const std::string out_good = (deluge::test::got_dir() / "shell/two-registry-mismatch-good").string();
		const std::string out_bad = (deluge::test::got_dir() / "shell/two-registry-mismatch-bad").string();
		std::error_code ec;
		std::filesystem::remove_all(out_good, ec);
		std::filesystem::remove_all(out_bad, ec);

		uitest::RunOptions opts;
		opts.initial_scene = SceneId{kDemo, 0};
		const std::string script = read_text((deluge::test::ui_scripts_dir() / "popup.txt").string());

		const uitest::RunResult a = uitest::run_script(script, good.reg, Services{}, out_good, opts);
		const uitest::RunResult b = uitest::run_script(script, bad.reg, Services{}, out_bad, opts);
		expect(a.error.has_value()).to_be_false();
		expect(b.error.has_value()).to_be_false();

		// "after-clip.oled0.pbm", not "popup.oled0.pbm" or "start.oled0.pbm": it is the
		// alphabetically-first name in the union of both trees (first_mismatch's own ordering),
		// and the extra pixel is only visible here because PopupScene owns the whole panel while
		// it is up, so DemoSceneExtraPixel::render_oled never runs for "popup" itself. Verified by
		// running this exact case rather than assumed.
		expect(uitest::detail::first_mismatch(out_good, out_bad)).to_equal(std::string("after-clip.oled0.pbm"));
	});

	it("errors, naming the snapshot, when a .state would need more than 256 lines (I-1)", _ {
		// 300 lines added directly to a StateLines would be silently truncated to 256; this
		// goes through the real product code path: a board wide enough that
		// FillScene's pad-only paint alone produces 320 `pad` lines, well past the 256-line
		// capacity. Writing a truncated golden with no diagnostic would be wrong;
		// it must be a run error that names the snapshot.
		FillRegistry r;
		const std::string out = (deluge::test::got_dir() / "shell/state-overflow").string();
		std::error_code ec;
		std::filesystem::remove_all(out, ec);

		uitest::RunOptions opts;
		opts.initial_scene = SceneId{kFill, 0};
		opts.board = &kFillBoard;
		const uitest::RunResult result = uitest::run_script("0 snapshot big\n10 quit\n", r.reg, Services{}, out, opts);

		expect(result.error.has_value()).to_be_true();
		expect(result.error->line).to_equal(uint16_t(0)); // an I/O-class failure, not a script line
		const std::string message(result.error->message);
		expect(message).to_contain("big");
		expect(message).to_contain(".state");
		expect(message).to_contain("256");
	});
});
// clang-format on

DELUGE_SPEC(scripts_spec, shell_scripts)
