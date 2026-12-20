/// @file
/// @brief `ScreensaverScene`, and the two animations (`Rainfall`, `Starfield`) in `src/ui/widgets/oled/`
///        that port the legacy `hid/display/` ones.
///
/// @par Against the real legacy Screensaver
///
/// The real, shipped `deluge::hid::display::Screensaver` runs its own `timerEvent()`, which draws on its own canvas
/// through its own `drawBlock`. The scene runs through a real `Shell` in lockstep beside it. The two 128x48 panels are
/// compared **pixel for pixel on every frame**, not only at the end.
///
/// @par The lockstep, and the one assumption it rests on
///
/// Both sides hold a `Rainfall`/`Starfield` whose generator seed is a member initialiser
/// (`0x1EAF7A11` / `0xCAFE5678`) and whose constructor calls `scatter()`. So a process-fresh legacy
/// `Screensaver::rainfall_` and a process-fresh `ScreensaverScene::rainfall_` are in identical
/// states, and stay identical as long as every `scatter()`/`advance()` on one is matched on the
/// other -- which is exactly what "the scene ports `timerEvent`" means. **The examples below
/// therefore each require the field they drive to be untouched when they start**, and each asserts
/// `Screensaver::isActive()` is false first. They are safe against each other because the DELUGE
/// examples touch only the two `Rainfall`s and the STARSCAPE ones only the two `Starfield`s; a
/// third example driving the same mode would have to re-establish the lockstep for itself.
///
/// @par Coverage this spec does NOT have, stated at the site
///
/// Four legacy behaviours have no port and so no comparison here; all four are policy, and all four are
/// `shell::Screensaver`'s half rather than the scene's. They are enumerated with citations in `screensaver_scene.h`'s
/// class doc: `settingsChanged()` (`hid/display/screensaver.cpp`), the permanent-popup / working-animation /
/// stem-export inhibitors (`Screensaver::timerEvent`) and with them the 1000 ms `kInhibitRecheckMS` re-arm that exists
/// only to run them, the `ScreensaverMode::OFF` early-outs (`Screensaver::noteActivity`, `Screensaver::timerEvent` and
/// `Screensaver::settingsChanged`, ported as the service's `idle_ms == 0`), and the `consumeFrameDirty` blit protocol
/// (`Screensaver::consumeFrameDirty` in `hid/display/screensaver.h`, `OLED::sendMainImage` in `hid/display/oled.cpp`,
/// whose port is the shell's `RepaintGate`). Counted as uncovered.

#include "definitions_cxx.hpp"
#include "gui/ui/shell_host/host_ports.h"
#include "libdeluge/board.h"
#include "project/device_settings.h"
#include "ui/scenes/overlay/screensaver_scene.h"
#include "ui/scenes/registry.h"

#include "ui/shell/profile.h"
#include "ui/shell/profiles/deluge.h"
#include "ui/shell/router.h"
#include "ui/shell/scene.h"
#include "ui/shell/shell.h"

#include "hid/display/screensaver.h"
#include "storage/flash_storage.h"

#include "support/mocks/fake_surfaces.h"
#include "ui/widgets/core/style.h"
#include "ui/widgets/oled/rainfall.h"
#include "ui/widgets/oled/starfield.h"
#include "unit/ui/gfx/support/pbm.h"

#include <cstddef>
#include <cstdint>
#include <string>

#include "cppspec.hpp"
#include "support/spec_main.h"
#include "unit/ui/gfx/support/golden.h"

using namespace deluge::ui::scenes;
using deluge::ui::scenes::overlay::kFrameIntervalMs;
using deluge::ui::scenes::overlay::kScreensaverSceneKind;
using deluge::ui::scenes::overlay::screensaver_scene;
using deluge::ui::shell::BoardProfile;
using deluge::ui::shell::deluge_profile;
using deluge::ui::shell::SceneId;
using deluge::ui::shell::SceneKind;
using deluge::ui::shell::Shell;
using deluge::ui::shell::ShellConfig;
using deluge::ui::widgets::oled::Rainfall;
using deluge::ui::widgets::oled::Starfield;

using LegacyScreensaver = deluge::hid::display::Screensaver;

namespace {

/// @brief A 128x64 single-panel board, so the same scene can be recorded at the other shipped
///        panel geometry.
constexpr DelugeDisplayDesc kDisplays64[] = {{128, 64, 0}};

DelugeBoard board_64() {
	DelugeBoard b = deluge::ui::shell::kDelugeBoard;
	b.display_height = 64;
	b.display_count = 1;
	b.displays = kDisplays64;
	return b;
}

const BoardProfile& profile_64() {
	static const BoardProfile p = [] {
		static constexpr const deluge::ui::widgets::core::Style* kStyles[] = {
		    &deluge::ui::widgets::core::kDelugeStyle64};
		BoardProfile q = deluge_profile();
		q.style_by_index = kStyles;
		return q;
	}();
	return p;
}

/// @brief A `Shell` over `FakeSurfaceSet` with the application's own registry -- which now fills
///        `SceneKind::Screensaver`.
struct Rig {
	const BoardProfile& profile;
	deluge::ui::shell::SceneRegistry reg = scene_registry();
	uitest::FakeSurfaceSet fake;
	Shell shell;

	Rig(const Rig&) = delete;
	Rig& operator=(const Rig&) = delete;

	/// @brief Tear the stack down, so `on_exit` always runs (every scene in `src/ui/scenes` is a process
	///        singleton, so a stale stack leaks into the next example).
	~Rig() {
		while (shell.stack().depth() > 0) {
			shell.stack().pop(SceneKind::Null);
		}
	}

	explicit Rig(const DelugeBoard& board = deluge::ui::shell::kDelugeBoard, const BoardProfile& p = deluge_profile(),
	             ShellConfig config = ShellConfig{})
	    : profile(p), fake(board, p), shell(fake, p, reg, deluge::ui::shell::Services{}, config) {}

	void open(uint16_t arg = 0) { shell.init(SceneId{kScreensaverSceneKind, arg}); }
	void tick(uint32_t at) { shell.tick(at); }
};

/// @brief The 128x48 canvas legacy's own `Screensaver` last rendered, as a PBM.
///
/// `Screensaver::getCanvas()` is legacy's real drawing surface -- the one `OLED::sendMainImage`
/// substitutes for `main` (`hid/display/oled.cpp`) -- so this is legacy's own pixels, drawn
/// by legacy's own `render`/`renderRainfall`/`renderStarfield`/`drawBlock`
/// (`hid/display/screensaver.cpp`), not a transcription of them.
std::string legacy_canvas_pbm() {
	return page_major_to_pbm(LegacyScreensaver::getCanvas().bytes().data(), 128, 48);
}

/// @brief Does @p pbm have any lit pixel at all?
///
/// The two header lines are skipped deliberately: `"P1\n128 48\n"` contains the character '1' three times, so a bare
/// `pbm.find('1')` answers "lit" for a completely blank panel. (A bare search would make the blank-mode check fail and
/// the "not two blank panels" checks pass for the wrong reason.)
/// @param pbm A P1 PBM, `page_major_to_pbm`'s own format.
/// @return True when at least one pixel row carries a '1'.
bool any_pixel(const std::string& pbm) {
	size_t at = pbm.find('\n');
	at = pbm.find('\n', at + 1) + 1;
	return pbm.find('1', at) != std::string::npos;
}

/// @brief @p count rows of @p pbm starting at row @p first, as a PBM of its own.
std::string rows(const std::string& pbm, int width, int first, int count) {
	std::string out = "P1\n" + std::to_string(width) + " " + std::to_string(count) + "\n";
	size_t at = pbm.find('\n');
	at = pbm.find('\n', at + 1) + 1;
	for (int i = 0; i < first; i++) {
		at = pbm.find('\n', at) + 1;
	}
	for (int i = 0; i < count; i++) {
		const size_t nl = pbm.find('\n', at);
		out += pbm.substr(at, nl - at + 1);
		at = nl + 1;
	}
	return out;
}

/// @brief Set the one setting both sides read (`FlashStorage::screensaverMode`, `storage/flash_storage.h`, which the
///        host device port answers the scene's mode row from) and leave the legacy screensaver deactivated. It installs
///        that port on the scene, because the specs share a process and cannot rely on the boot wiring having run.
void set_mode(::ScreensaverMode mode) {
	LegacyScreensaver::noteActivity(); // `Screensaver::noteActivity` (`hid/display/screensaver.cpp`): deactivate if
	                                   // showing.
	FlashStorage::screensaverMode = mode;
	screensaver_scene().set_device(deluge::gui::shell_host::host_ports().device);
}

} // namespace

// clang-format off
describe screensaver_scene_spec_body("scenes::overlay::ScreensaverScene", $ {

	// ---- The move -----------------------------------------------------------------------------

	// ---- The scene, against the real legacy Screensaver ----------------------------------------

	it("draws pixel for pixel what the real legacy Screensaver draws, every frame, in DELUGE mode", _ {
		// The lockstep's precondition: legacy's `rainfall_` and the scene's are both process-fresh.
		// See this file's header for why that is what makes the two comparable.
		expect(LegacyScreensaver::isActive()).to_be_false();
		set_mode(::ScreensaverMode::DELUGE);

		Rig r;
		r.open();                       // `on_enter` -> `rainfall_.scatter()`
		LegacyScreensaver::timerEvent(); // `!active_` -> `rainfall_.scatter()` + `render()`
		expect(LegacyScreensaver::isActive()).to_be_true();

		uint32_t now = 0;
		r.tick(now); // the activation frame
		expect(r.fake.pbm(0)).to_equal(legacy_canvas_pbm());

		// Every frame, not just the last one: a per-frame comparison is what catches a port that
		// drifts one advance ahead or behind, which an end-state comparison cannot see.
		for (int32_t frame = 0; frame < 300; frame++) {
			LegacyScreensaver::timerEvent(); // one `advance()` + `render()`
			now += kFrameIntervalMs;
			r.tick(now); // quiet-ticked: no pad, no button, no encoder
			expect(r.fake.pbm(0)).to_equal(legacy_canvas_pbm());
		}

		// Not a comparison of two blank panels: the field really is drawing.
		expect(any_pixel(r.fake.pbm(0))).to_be_true();
		LegacyScreensaver::noteActivity();
	});

	it("draws pixel for pixel what the real legacy Screensaver draws, every frame, in STARSCAPE "
	   "mode", _ {
		expect(LegacyScreensaver::isActive()).to_be_false();
		set_mode(::ScreensaverMode::STARSCAPE);

		Rig r;
		r.open();
		LegacyScreensaver::timerEvent();

		uint32_t now = 0;
		r.tick(now);
		expect(r.fake.pbm(0)).to_equal(legacy_canvas_pbm());

		for (int32_t frame = 0; frame < 300; frame++) {
			LegacyScreensaver::timerEvent();
			now += kFrameIntervalMs;
			r.tick(now);
			expect(r.fake.pbm(0)).to_equal(legacy_canvas_pbm());
		}
		expect(any_pixel(r.fake.pbm(0))).to_be_true();
		LegacyScreensaver::noteActivity();
	});

	// ---- Cadence, modes, and the surfaces ------------------------------------------------------

	it("reports a frame deadline only for the animated modes, and repaints only the OLED", _ {
		set_mode(::ScreensaverMode::DELUGE);
		Rig r;
		r.open();
		auto& scene = screensaver_scene();
		expect(scene.timer_repaints().oled).to_be_true();
		expect(scene.timer_repaints().grid).to_be_false();
		expect(scene.next_timer().has_value()).to_be_true();
		expect(*scene.next_timer()).to_equal(kFrameIntervalMs);

		// `isAnimated` (`hid/display/screensaver.cpp`): STARSCAPE and DELUGE only. The scene reads the mode on its
		// tick, so each change is ticked before the question.
		FlashStorage::screensaverMode = ::ScreensaverMode::STARSCAPE;
		r.tick(0);
		expect(scene.mode()).to_equal(deluge::project::ScreensaverMode::STARSCAPE);
		expect(scene.next_timer().has_value()).to_be_true();
		FlashStorage::screensaverMode = ::ScreensaverMode::BLANK;
		r.tick(1);
		expect(scene.next_timer().has_value()).to_be_false();
		FlashStorage::screensaverMode = ::ScreensaverMode::OFF;
		r.tick(2);
		expect(scene.next_timer().has_value()).to_be_false();
	});

	it("blanks the panel in BLANK mode, and leaves the grid and the input focus alone in every "
	   "mode", _ {
		set_mode(::ScreensaverMode::BLANK);
		Rig r;
		r.open();
		auto& scene = screensaver_scene();
		r.tick(0);

		// Legacy's BLANK: "a cleared canvas is the whole picture"
		// (`Screensaver::render` in `hid/display/screensaver.cpp`).
		expect(any_pixel(r.fake.pbm(0))).to_be_false();

		// Opaque on Main and nowhere else: legacy substitutes its canvas for `main` alone
		// (`OLED::sendMainImage` in `hid/display/oled.cpp`).
		expect(scene.oled_transparent(deluge::ui::shell::SurfaceRole::Main)).to_be_false();
		expect(scene.oled_transparent(deluge::ui::shell::SurfaceRole::Aux)).to_be_true();
		// Legacy never touches `PadLEDs` while showing, so neither dim nor base.
		expect(scene.is_grid_overlay()).to_be_true();
		// And it is not a `UI`: the press that wakes it is never swallowed by waking it.
		expect(scene.input_transparent()).to_be_true();
	});

	it("draws the same animation band at both panel geometries", _ {
		set_mode(::ScreensaverMode::STARSCAPE);
		Rig r48;
		r48.open(0x4444);
		r48.tick(0);

		Rig r64{board_64(), profile_64()};
		r64.open(0x4444); // the same seed, so the same field
		r64.tick(0);

		// The animation's own band is canvas rows `kTopmost`..`kHeight` (5..47), which the frame's
		// origin puts at panel-local rows 0..42 on the 48-row profile (`visible_top` 5) and at
		// 5..47 on the 64-row one (`visible_top` 0). `page_major_to_pbm` is canvas-absolute on
		// both, so the same absolute rows must match.
		expect(rows(r48.fake.pbm(0), 128, Rainfall::kTopmost, Rainfall::kVisibleHeight))
		    .to_equal(rows(r64.fake.pbm(0), 128, Rainfall::kTopmost, Rainfall::kVisibleHeight));

		// And the 64-row panel is blank outside that band -- the animation does not spill into the
		// rows legacy's `drawBlock` clips away.
		expect(any_pixel(rows(r64.fake.pbm(0), 128, Rainfall::kHeight, 64 - Rainfall::kHeight))).to_be_false();
		// ... nor above it, on either panel: `drawBlock` clips rows 0-4 away too.
		expect(any_pixel(rows(r64.fake.pbm(0), 128, 0, Rainfall::kTopmost))).to_be_false();
		expect(any_pixel(rows(r48.fake.pbm(0), 128, 0, Rainfall::kTopmost))).to_be_false();
		// And the band really is drawing something, so the equality above is not two blank bands.
		expect(any_pixel(rows(r48.fake.pbm(0), 128, Rainfall::kTopmost, Rainfall::kVisibleHeight))).to_be_true();
	});

	it("renders the rainfall golden", _ {
		set_mode(::ScreensaverMode::DELUGE);
		Rig r;
		r.open(0x7777);
		r.tick(0);
		expect_golden(self, "ui/scenes/screensaver_rainfall_48.pbm", r.fake.pbm(0));
	});

	it("renders the starfield golden", _ {
		set_mode(::ScreensaverMode::STARSCAPE);
		Rig r;
		r.open(0x7777);
		r.tick(0);
		expect_golden(self, "ui/scenes/screensaver_starfield_48.pbm", r.fake.pbm(0));
	});
});
// clang-format on

DELUGE_SPEC(screensaver_scene_spec, screensaver_scene_spec_body)
