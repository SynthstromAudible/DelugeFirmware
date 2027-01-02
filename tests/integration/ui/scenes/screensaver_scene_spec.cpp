/// @file
/// @brief `ScreensaverScene`, and the two animations (`Rainfall`, `Starfield`) in `src/ui/widgets/oled/`.
///
/// @par Coverage this spec does NOT have, stated at the site
///
/// The policy around the scene is `shell::Screensaver`'s, not the scene's: when it comes up, what holds it off, and
/// `ScreensaverMode::OFF` as the service's `idle_ms == 0`. `lifecycle_spec.cpp` and `boot_wiring_spec.cpp` cover it.

#include "definitions_cxx.hpp"
#include "libdeluge/board.h"
#include "ports/host_ports.h"
#include "project/device_settings.h"
#include "ui/scenes/overlay/screensaver_scene.h"
#include "ui/scenes/registry.h"

#include "storage/flash_storage.h"

#include "support/mocks/fake_surfaces.h"

#include <cstddef>
#include <cstdint>
#include <string>

#include "cppspec.hpp"
#include "support/spec_main.h"
#include "unit/ui/gfx/support/golden.h"
import deluge.ui.widgets.core.style;
import deluge.ui.widgets.oled.rainfall;
import deluge.ui.widgets.oled.starfield;
import deluge.ui.shell.profile;
import deluge.ui.shell.profiles.deluge;
import deluge.ui.shell.router;
import deluge.ui.shell.scene;
import deluge.ui.shell.shell;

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

/// @brief Does @p pbm have any lit pixel at all?
///
/// The two header lines are skipped deliberately: `"P1\n128 48\n"` contains the character '1' three times, so a bare
/// `pbm.find('1')` answers "lit" for a completely blank panel. (A bare search would make the blank-mode check fail and
/// the "not two blank panels" checks pass for the wrong reason.)
/// @param pbm A P1 PBM, as `FakeSurfaceSet::pbm` gives it.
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

/// @brief Set the one setting the scene reads (`FlashStorage::screensaverMode`, `storage/flash_storage.h`, which the
///        host device port answers the scene's mode row from). It installs that port on the scene, because the specs
///        share a process and cannot rely on the boot wiring having run.
void set_mode(::ScreensaverMode mode) {
	FlashStorage::screensaverMode = mode;
	screensaver_scene().set_device(deluge::ports::host_ports().device);
}

} // namespace

// clang-format off
describe screensaver_scene_spec_body("scenes::overlay::ScreensaverScene", $ {

	// ---- The animation ---------------------------------------------------------------------------

	it("keeps drawing, and keeps moving, frame after frame in both animated modes", _ {
		for (const ::ScreensaverMode mode : {::ScreensaverMode::DELUGE, ::ScreensaverMode::STARSCAPE}) {
			set_mode(mode);
			Rig r;
			r.open(0x5555);
			uint32_t now = 0;
			r.tick(now);
			std::string last = r.fake.pbm(0);
			int32_t moved = 0;
			bool always_drawn = any_pixel(last);
			for (int32_t frame = 0; frame < 60; frame++) {
				now += kFrameIntervalMs;
				r.tick(now); // quiet-ticked: no pad, no button, no encoder
				const std::string shown = r.fake.pbm(0);
				always_drawn = always_drawn && any_pixel(shown);
				moved += shown != last ? 1 : 0;
				last = shown;
			}
			expect(always_drawn).to_be_true();
			expect(moved).to_be_greater_than(int32_t{30});
		}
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

		// `isAnimated` (`origin/main:src/deluge/hid/display/screensaver.cpp`): STARSCAPE and DELUGE only. The scene reads the mode on its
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
		// (`Screensaver::render` in `origin/main:src/deluge/hid/display/screensaver.cpp`).
		expect(any_pixel(r.fake.pbm(0))).to_be_false();

		// Opaque on Main and nowhere else: legacy substitutes its canvas for `main` alone
		// (`OLED::sendMainImage` in `origin/main:src/deluge/hid/display/oled.cpp`).
		expect(scene.oled_transparent(deluge::ui::shell::SurfaceRole::Main)).to_be_false();
		expect(scene.oled_transparent(deluge::ui::shell::SurfaceRole::Aux)).to_be_true();
		// Legacy never touches `PadLEDs` (`origin/main:src/deluge/hid/led/pad_leds.h`) while showing, so neither dim
		// nor base.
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
		// 5..47 on the 64-row one (`visible_top` 0). `FakeSurfaceSet::pbm` is canvas-absolute on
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
