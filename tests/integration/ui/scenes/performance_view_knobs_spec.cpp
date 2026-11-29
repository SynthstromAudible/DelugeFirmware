// The performance view's FX columns act on the song, through the view hosted as the root: a stutter column stuttering
// while held and ending on release or on leaving the view, its value shown as a length when the song's stutter is
// quantized, and the gold knob's popup suppressed for the param the view already shows.

#include "gui/ui/shell_host/host_ports.h"
#include "gui/ui/shell_runtime.h"
#include "gui/ui/ui.h"
#include "gui/ui_timer_manager.h"
#include "gui/views/performance_root.h"
#include "gui/views/view.h"
#include "hid/button.h"
#include "host/chains/params.h"
#include "model/song/song.h"
#include "ui/scenes/performance/performance_scene.h"

#include "support/song_fixture.h"

#include "cppspec.hpp"

#include "support/spec_main.h"

#include <cstdint>
#include <string>

namespace {

/// The default layout's stutter column.
constexpr int32_t kStutterColumn = 15;

deluge::ui::scenes::performance::PerformanceScene& scene() {
	return deluge::ui::scenes::performance::performance_scene();
}

/// @brief A song with the performance view as its root, opened through its root view on the firmware's shell.
struct PerformanceRig {
	deluge::ui::scenes::spec::SongFixture f = deluge::ui::scenes::spec::make_synth_song();
	Song* const saved_song = currentSong;
	PerformanceRig() {
		currentSong = f.song;
		scene().set_ports(&deluge::gui::shell_host::host_ports());
		scene().reset();
		setRootUILowLevel(&performanceView);
		(void)performanceView.opened();
		tick();
	}
	PerformanceRig(const PerformanceRig&) = delete;
	PerformanceRig& operator=(const PerformanceRig&) = delete;
	~PerformanceRig() {
		currentUIMode = UI_MODE_NONE;
		view.releaseActiveModControllable();
		nullifyUIs();
		deluge::gui::ui::shellRuntime().shell().stack().reset();
		deluge::gui::ui::shellRuntime().setRootHost(nullptr);
		uiTimerManager.unsetTimer(TimerName::UI_SPECIFIC);
		scene().reset();
		currentSong = saved_song;
	}
	/// @brief The guest's timer: the shell takes the input fed since, and draws.
	static void tick() { (void)performanceView.timerCallback(); }
	static void pad(int32_t x, int32_t y, int32_t velocity) {
		(void)performanceView.padAction(x, y, velocity);
		tick();
	}
};

} // namespace

// clang-format off
describe performance_view_knobs("the performance view's FX columns, on the song", ${
	it("stutters while a stutter column is held and ends it on release", _ {
		PerformanceRig rig;
		PerformanceRig::pad(kStutterColumn, 3, 127);
		expect(isUIModeActive(UI_MODE_STUTTERING)).to_be_true();
		PerformanceRig::pad(kStutterColumn, 3, 0);
		expect(isUIModeActive(UI_MODE_STUTTERING)).to_be_false();
	});

	it("ends a performance-view stutter when the view is left", _ {
		PerformanceRig rig;
		PerformanceRig::pad(kStutterColumn, 5, 127);
		expect(isUIModeActive(UI_MODE_STUTTERING)).to_be_true();
		(void)performanceView.buttonAction(deluge::hid::button::KEYBOARD, true);
		PerformanceRig::tick();
		expect(isUIModeActive(UI_MODE_STUTTERING)).to_be_false();
		expect(getRootUI() == &performanceView).to_equal(false);
	});

	it("shows a quantized stutter column's value as a length, and an unquantized one's as a number", _ {
		PerformanceRig rig;
		deluge::model::changeEffects(*rig.f.song->live.master_channel.effectsOwner(), [](deluge::effects::EffectStates& e) { e.stutter.quantized = true; });
		scene().reset();
		(void)performanceView.opened();
		PerformanceRig::tick();
		PerformanceRig::pad(kStutterColumn, 0, 127);
		expect(std::string{scene().present_display().value}).to_equal("4ths");
		PerformanceRig::pad(kStutterColumn, 0, 0);
		PerformanceRig::pad(kStutterColumn, 7, 127);
		expect(std::string{scene().present_display().value}).to_equal("64ths");
		PerformanceRig::pad(kStutterColumn, 7, 0);
		deluge::model::changeEffects(*rig.f.song->live.master_channel.effectsOwner(), [](deluge::effects::EffectStates& e) { e.stutter.quantized = false; });
		PerformanceRig::pad(kStutterColumn, 7, 127);
		const std::string numbered{scene().present_display().value};
		expect(numbered.empty()).to_be_false();
		expect(numbered.find("ths")).to_equal(std::string::npos);
		PerformanceRig::pad(kStutterColumn, 7, 0);
	});

	it("takes over the gold knob's popup for the param it shows, and only that one", _ {
		PerformanceRig rig;
		PerformanceRig::pad(0, 4, 127); // the default layout's first column: the song's low-pass frequency
		expect(performanceViewShowsParam(deluge::host::chains::param::kLpfFrequency, 10)).to_be_true();
		expect(performanceViewShowsParam(deluge::host::chains::param::kHpfFrequency, 10)).to_be_false();
		PerformanceRig::pad(0, 4, 0);
	});

	it("claims no write while another view is the root", _ {
		PerformanceRig rig;
		PerformanceRig::pad(0, 4, 127);
		nullifyUIs();
		expect(performanceViewShowsParam(deluge::host::chains::param::kLpfFrequency, 10)).to_be_false();
	});
});
// clang-format on

CPPSPEC_SPEC(performance_view_knobs)
