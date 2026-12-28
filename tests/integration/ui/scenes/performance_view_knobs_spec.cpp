// The performance view's FX columns act on the song, through the view hosted as the root: a stutter column stuttering
// while held and ending on release or on leaving the view, its value shown as a length when the song's stutter is
// quantized, and the gold knob's popup suppressed for the param the view already shows.

#include "board_layout.hpp"
#include "definitions_cxx.hpp"
#include "effects/state.h"
#include "gui/ui/root_ui.h"
#include "gui/ui/shell_root_view.h"
#include "gui/ui/shell_runtime.h"
#include "gui/ui/ui.h"
#include "gui/views/performance_root.h"
#include "gui/views/session_root.h"
#include "hid/button.h"
#include "hid/buttons.h"
#include "hid/display/oled.h"
#include "host/chains/params.h"
#include "model/action/action.h"
#include "model/action/action_logger.h"
#include "model/song/song.h"
#include "modulation/action/action_type.h"
#include "ports/host_ports.h"
#include "ports/knob_focus.h"
#include "ports/view.h"
#include "processing/engines/audio_engine.h"
#include "project/lane_write_scope.h"
#include "support/held_gestures.h"
#include "support/root_input.h"
#include "support/root_view_is.h"
#include "ui/scenes/performance/performance_scene.h"
#include "ui/scenes/performance/performance_state.h"
#include "ui/shell/gesture.h"
#include "ui/shell/profile.h"
#include "ui/widgets/core/led_frame.h"

#include "support/popup_capture.h"
#include "support/printers/optional_printer.h"
#include "support/song_fixture.h"

#include "ui/scenes/session/session_scene.h"

#include "board_layout.hpp"
#include "definitions_cxx.hpp"
#include "effects/state.h"
#include "plugin/types/param.h"
#include "support/current_song.h"
#include "ui/scenes/bind/ports/performance_params.h"
#include "ui/scenes/bind/ports/ports.h"
#include <cstdint>
#include <optional>
#include <string>

#include "cppspec.hpp"

namespace {

/// The default layout's stutter column.
constexpr int32_t kStutterColumn = 15;

/// @return How many steps the undo history holds.
int32_t undo_steps() {
	int32_t steps = 0;
	for (const Action* step = actionLogger.firstAction[BEFORE]; step != nullptr; step = step->nextAction) {
		++steps;
	}
	return steps;
}

deluge::ui::scenes::performance::PerformanceScene& scene() {
	return deluge::ui::scenes::performance::performance_scene();
}

/// @brief A song with the performance view as its root, opened through its root view on the firmware's shell.
struct PerformanceRig {
	deluge::ui::scenes::spec::SongFixture f = deluge::ui::scenes::spec::make_synth_song();
	Song* const saved_song = currentSong;
	const uint32_t saved_samples = AudioEngine::audioSampleTimer;
	PerformanceRig() {
		deluge::test::make_current(f.song);
		scene().set_ports(&deluge::ports::host_ports());
		scene().reset();
		seat_root(deluge::ui::scenes::root_kind::kPerformance);
		(void)deluge::gui::ui::shellRootView.open(deluge::ui::scenes::root_kind::kPerformance);
		tick();
	}
	PerformanceRig(const PerformanceRig&) = delete;
	PerformanceRig& operator=(const PerformanceRig&) = delete;
	~PerformanceRig() {
		deluge::ui::test::root_input::let_go();
		deluge::ui::scenes::spec::stage({});
		deluge::ports::release_knobs();
		nullifyUIs();
		deluge::gui::ui::shellRuntime().shell().stack().reset();
		deluge::gui::ui::ShellRuntime::cancelWake();
		scene().reset();
		deluge::test::make_current(saved_song);
		AudioEngine::audioSampleTimer = saved_samples; // the examples move the clock
	}
	/// @brief The guest's timer: the shell takes the input fed since, and draws.
	static void tick() { (void)deluge::gui::ui::shellRootView.timerCallback(); }
	static void pad(int32_t x, int32_t y, int32_t velocity) {
		deluge::ui::test::root_input::pad(x, y, velocity);
		tick();
	}
};

} // namespace

// clang-format off
describe performance_view_knobs("the performance view's FX columns, on the song", ${
	it("folds the writes made between fold_writes on and off into the newest step, which one undo takes back", _ {
		PerformanceRig rig;
		namespace gp = deluge::host::chains::param;
		deluge::ui::scenes::bind::PerformanceParams& params = *deluge::ports::host_ports().performance;
		actionLogger.deleteAllLogs();
		const std::optional<int32_t> lpf = params.knob_pos(gp::kLpfFrequency);
		const std::optional<int32_t> reverb = params.knob_pos(gp::kReverbAmount);
		expect(params.set_knob_pos(gp::kLpfFrequency, -20)).to_be_true(); // an older step
		params.close_step();
		expect(undo_steps()).to_equal(1);

		params.fold_writes(true);
		expect(params.set_knob_pos(gp::kReverbAmount, 20)).to_be_true();
		params.fold_writes(false);

		expect(undo_steps()).to_equal(1);
		expect(actionLogger.revert(BEFORE, false, false)).to_be_true();
		expect(params.knob_pos(gp::kReverbAmount)).to_equal(reverb);
		expect(params.knob_pos(gp::kLpfFrequency)).to_equal(lpf);
		expect(undo_steps()).to_equal(0);
	});

	it("leaves no step for folded writes when the history has none", _ {
		PerformanceRig rig;
		namespace gp = deluge::host::chains::param;
		deluge::ui::scenes::bind::PerformanceParams& params = *deluge::ports::host_ports().performance;
		actionLogger.deleteAllLogs();
		params.fold_writes(true);
		expect(params.set_knob_pos(gp::kReverbAmount, 20)).to_be_true();
		params.fold_writes(false);
		expect(undo_steps()).to_equal(0);
	});

	it("folds into the step under an empty record step the writes' first step drops", _ {
		PerformanceRig rig;
		namespace gp = deluge::host::chains::param;
		deluge::ui::scenes::bind::PerformanceParams& params = *deluge::ports::host_ports().performance;
		actionLogger.deleteAllLogs();
		const std::optional<int32_t> lpf = params.knob_pos(gp::kLpfFrequency);
		const std::optional<int32_t> reverb = params.knob_pos(gp::kReverbAmount);
		expect(params.set_knob_pos(gp::kLpfFrequency, -20)).to_be_true(); // an older step
		params.close_step();
		(void)actionLogger.getNewAction(ActionType::RECORD, ActionAddition::NOT_ALLOWED); // armed, nothing taken
		expect(undo_steps()).to_equal(2);

		params.fold_writes(true);
		expect(params.set_knob_pos(gp::kReverbAmount, 20)).to_be_true();
		params.fold_writes(false);

		expect(undo_steps()).to_equal(1);
		expect(actionLogger.revert(BEFORE, false, false)).to_be_true();
		expect(params.knob_pos(gp::kReverbAmount)).to_equal(reverb);
		expect(params.knob_pos(gp::kLpfFrequency)).to_equal(lpf);
	});

	it("keeps the redo history across folded writes", _ {
		PerformanceRig rig;
		namespace gp = deluge::host::chains::param;
		deluge::ui::scenes::bind::PerformanceParams& params = *deluge::ports::host_ports().performance;
		actionLogger.deleteAllLogs();
		expect(params.set_knob_pos(gp::kLpfFrequency, -20)).to_be_true(); // an older step
		params.close_step();
		expect(params.set_knob_pos(gp::kHpfFrequency, 20)).to_be_true(); // a step undone
		params.close_step();
		expect(actionLogger.revert(BEFORE, false, false)).to_be_true();

		params.fold_writes(true);
		expect(params.set_knob_pos(gp::kReverbAmount, 20)).to_be_true();
		params.fold_writes(false);

		expect(undo_steps()).to_equal(1);
		expect(actionLogger.firstAction[AFTER]).not_().to_be_null();
	});

	it("stutters while a stutter column is held and ends it on release", _ {
		PerformanceRig rig;
		PerformanceRig::pad(kStutterColumn, 3, 127);
		expect(deluge::ports::view::held(deluge::ui::shell::Gesture::Stuttering)).to_be_true();
		PerformanceRig::pad(kStutterColumn, 3, 0);
		expect(deluge::ports::view::held(deluge::ui::shell::Gesture::Stuttering)).to_be_false();
	});

	it("ends a performance-view stutter when the view is left", _ {
		PerformanceRig rig;
		PerformanceRig::pad(kStutterColumn, 5, 127);
		expect(deluge::ports::view::held(deluge::ui::shell::Gesture::Stuttering)).to_be_true();
		deluge::ui::test::root_input::button(deluge::ui::shell::ButtonId::Keyboard, true);
		PerformanceRig::tick();
		expect(deluge::ports::view::held(deluge::ui::shell::Gesture::Stuttering)).to_be_false();
		expect(deluge::ui::scenes::spec::app_root_is(deluge::ui::scenes::root_kind::kPerformance)).to_be_false();
	});

	it("shows a quantized stutter column's value as a length, and an unquantized one's as a number", _ {
		PerformanceRig rig;
		{
			const deluge::project::LaneWriteScope seed{deluge::project::LaneWrite::Fresh}; // the spec's seed
			deluge::model::changeEffects(*rig.f.song->live.master_channel.effectsOwner(), [](deluge::effects::EffectStates& e) { e.stutter.quantized = true; });
		}
		scene().reset();
		(void)deluge::gui::ui::shellRootView.open(deluge::ui::scenes::root_kind::kPerformance);
		PerformanceRig::tick();
		PerformanceRig::pad(kStutterColumn, 0, 127);
		expect(std::string{scene().present_display().value}).to_equal("4ths");
		PerformanceRig::pad(kStutterColumn, 0, 0);
		PerformanceRig::pad(kStutterColumn, 7, 127);
		expect(std::string{scene().present_display().value}).to_equal("64ths");
		PerformanceRig::pad(kStutterColumn, 7, 0);
		{
			const deluge::project::LaneWriteScope seed{deluge::project::LaneWrite::Fresh}; // the spec's seed
			deluge::model::changeEffects(*rig.f.song->live.master_channel.effectsOwner(), [](deluge::effects::EffectStates& e) { e.stutter.quantized = false; });
		}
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

	it("keeps a held column's press, and shows the new value, when a gold knob writes its param", _ {
		PerformanceRig rig;
		PerformanceRig::pad(0, 5, 127);
		expect(scene().state().press[0].row.has_value()).to_be_true();
		// A write that is not the column's own and not an undo: what a gold knob does to the song's param.
		(void)deluge::ports::host_ports().performance->set_knob_pos(deluge::host::chains::param::kLpfFrequency, 30);
		expect(performanceViewShowsParam(deluge::host::chains::param::kLpfFrequency, 30)).to_be_true();
		// The notice drain's whole-screen render the write's redraw causes (`notify_drain`'s `Dirty::Oled` arm).
		deluge::gui::ui::shellRootView.renderOLED(deluge::hid::display::OLED::main);
		PerformanceRig::tick();
		expect(scene().state().press[0].row.has_value()).to_be_true();
		expect(scene().state().fx_display.has_value()).to_be_true();
		PerformanceRig::pad(0, 5, 0);
	});

	it("shows its own display after legacy renders the whole screen, as main's renderOLED draws it", _ {
		PerformanceRig rig;
		PerformanceRig::pad(kStutterColumn, 7, 127);
		expect(scene().state().fx_display.has_value()).to_be_true();
		// `renderUIsForOled` (a mod encoder's push, a popup ending): the root view's whole-screen render.
		deluge::gui::ui::shellRootView.renderOLED(deluge::hid::display::OLED::main);
		expect(scene().state().fx_display.has_value()).to_be_false();
		PerformanceRig::pad(kStutterColumn, 7, 0);
	});

	it("ends SAVE's hold on SAVE + KEYBOARD, so SAVE's release opens no song saver", _ {
		PerformanceRig rig;
		// SAVE as the device's button path takes it: the global controls hold it.
		(void)Buttons::buttonAction(deluge::hid::button::SAVE, true);
		PerformanceRig::tick();
		expect(deluge::ports::view::held(deluge::ui::shell::Gesture::SaveHeld)).to_be_true("SAVE holds");
		(void)Buttons::buttonAction(deluge::hid::button::KEYBOARD, true);
		PerformanceRig::tick();
		expect(deluge::ports::view::held(deluge::ui::shell::Gesture::SaveHeld)).to_be_false();
		expect(deluge::ui::scenes::spec::app_root_is(deluge::ui::scenes::root_kind::kPerformance)).to_be_true();
		(void)Buttons::buttonAction(deluge::hid::button::KEYBOARD, false);
		(void)Buttons::buttonAction(deluge::hid::button::SAVE, false);
		PerformanceRig::tick();
	});

	it("saves on SAVE + KEYBOARD through the device's own button dispatch, and stays", _ {
		PerformanceRig rig;
		// Value editing, a row's value changed: `p30-performance-save`'s path to the chord.
		deluge::ui::test::root_input::button(deluge::ui::shell::ButtonId::Shift, true);
		deluge::ui::test::root_input::button(deluge::ui::shell::ButtonId::Keyboard, true);
		PerformanceRig::tick();
		deluge::ui::test::root_input::button(deluge::ui::shell::ButtonId::Keyboard, false);
		deluge::ui::test::root_input::button(deluge::ui::shell::ButtonId::Shift, false);
		PerformanceRig::tick();
		PerformanceRig::pad(0, 3, 64);
		PerformanceRig::pad(0, 3, 0);
		deluge::ui::test::root_input::select(4);
		PerformanceRig::tick();
		// The script's timing: KEYBOARD 100 ms into SAVE's hold, SAVE released 200 ms in.
		const auto at = [](uint32_t ms) {
			AudioEngine::audioSampleTimer += ms * 44;
			PerformanceRig::tick();
		};
		deluge::ui::test::root_input::button(deluge::ui::shell::ButtonId::Save, true);
		at(100);
		deluge::ui::test::root_input::button(deluge::ui::shell::ButtonId::Keyboard, true);
		at(20);
		deluge::ui::test::root_input::button(deluge::ui::shell::ButtonId::Keyboard, false);
		at(80);
		deluge::ui::test::root_input::button(deluge::ui::shell::ButtonId::Save, false);
		at(700);
		expect(deluge::ui::scenes::spec::app_root_is(deluge::ui::scenes::root_kind::kPerformance)).to_be_true();
		expect(deluge::ui::scenes::spec::app_current_is(deluge::ui::scenes::root_kind::kPerformance)).to_be_true();
	});

	it("ends the opening KEYBOARD press's peek at the next KEYBOARD press, whichever arm takes it", _ {
		PerformanceRig rig;
		const auto at = [](uint32_t ms) {
			AudioEngine::audioSampleTimer += ms * 44;
			PerformanceRig::tick();
		};
		performanceViewOpenedByKeyboard(); // the session's KEYBOARD, released at once
		at(20);
		deluge::ui::test::root_input::button(deluge::ui::shell::ButtonId::Shift, true);
		deluge::ui::test::root_input::button(deluge::ui::shell::ButtonId::Keyboard, true); // the walk into value editing
		at(20);
		deluge::ui::test::root_input::button(deluge::ui::shell::ButtonId::Shift, false);
		at(2000); // well past the hold time
		deluge::ui::test::root_input::button(deluge::ui::shell::ButtonId::Keyboard, false);
		at(20);
		expect(deluge::ui::scenes::spec::app_root_is(deluge::ui::scenes::root_kind::kPerformance)).to_be_true();
	});

	it("shows the held column's param again when a gold knob moves it, and only then", _ {
		PerformanceRig rig;
		PerformanceRig::pad(0, 4, 127); // the song's low-pass frequency
		// Through the root view: a turn that moves it shows it (the knob's popup is over it).
		deluge::gui::ui::shellRootView.renderOLED(deluge::hid::display::OLED::main); // the press's FX display taken down
		(void)deluge::ports::host_ports().performance->set_knob_pos(deluge::host::chains::param::kLpfFrequency, 30);
		deluge::gui::ui::shellRootView.modEncoderAction(1, 1);
		PerformanceRig::tick();
		expect(scene().state().fx_display.has_value()).to_be_true();
		// The scene's half: a turn that leaves the held param where it was draws nothing (`getParameterValue`'s
		// compare against the press's last reading).
		deluge::gui::ui::shellRootView.renderOLED(deluge::hid::display::OLED::main); // the notice drain's render of that redraw
		expect(scene().state().fx_display.has_value()).to_be_true();
		deluge::gui::ui::shellRootView.renderOLED(deluge::hid::display::OLED::main); // a whole-screen render: the view's own display
		expect(scene().mod_knob_turned()).to_be_false();
		expect(scene().state().fx_display.has_value()).to_be_false();
		PerformanceRig::pad(0, 4, 0);
	});

	it("lets a stutter go on the stutter knob's push, and keeps the push while a stutter column is held", _ {
		PerformanceRig rig;
		// The scene's half (`gui/views/performance_root.cpp` tells it the push is the stutter knob's: mod 6's upper).
		PerformanceRig::pad(kStutterColumn, 3, 127);
		expect(deluge::ports::view::held(deluge::ui::shell::Gesture::Stuttering)).to_be_true();
		expect(scene().mod_knob_pushed(/*on=*/true, /*stutter_knob=*/false)).to_be_true(); // held and stuttering
		expect(scene().mod_knob_pushed(/*on=*/true, /*stutter_knob=*/true)).to_be_false();
		expect(deluge::ports::view::held(deluge::ui::shell::Gesture::Stuttering)).to_be_false();
		PerformanceRig::pad(kStutterColumn, 3, 0);
	});

	it("restarts its blinks' shared phase on entering an editing mode, as blinkLed does", _ {
		using deluge::ui::widgets::core::BlinkRate;
		PerformanceRig rig;
		deluge::ui::widgets::core::LedFrame frame;
		const auto restarted = [&] {
			frame.begin(0);
			scene().leds(frame);
			return frame.restart_requested(BlinkRate::Normal).has_value();
		};
		(void)restarted(); // whatever opening asked for
		expect(restarted()).to_be_false();
		scene().set_editing_mode(deluge::ui::scenes::performance::EditingMode::Value);
		expect(restarted()).to_be_true();
		expect(restarted()).to_be_false();
	});

	it("runs the session's own timer beneath it: a held section pad opens its repeats editor", _ {
		// `PerformanceView::timerCallback` forwarded to the session view's `timerCallback`; here the session scene beneath takes
		// the sidebar and keeps the hold's deadline, which the view's timer runs.
		deluge::ui::scenes::spec::PopupCapture popups;
		PerformanceRig rig;
		rig.f.song->persistentView.sessionLayout = SessionLayoutType::SessionLayoutTypeRows;
		const int32_t row = -rig.f.song->persistentView.songViewYScroll; // the row the song's one clip is on
		expect(row).to_be_greater_than(-1);
		PerformanceRig::pad(kDisplayWidth + 1, row, 64); // its section pad
		expect(deluge::ui::scenes::session::session_scene().next_timer().has_value()).to_be_true();
		popups.clear();
		AudioEngine::audioSampleTimer += 400 * 44;
		PerformanceRig::tick();
		std::string seen;
		for (const std::string& p : popups.seen()) {
			seen += p;
		}
		expect(seen).to_contain("Repeats");
		PerformanceRig::pad(kDisplayWidth + 1, row, 0);
	});

	it("leaves the next whole-screen render alone after an outside write it did not show", _ {
		PerformanceRig rig;
		PerformanceRig::pad(0, 4, 127); // the low-pass frequency held, its FX display up
		expect(performanceViewShowsParam(deluge::host::chains::param::kReverbAmount, 10)).to_be_false();
		deluge::gui::ui::shellRootView.renderOLED(deluge::hid::display::OLED::main); // a whole-screen render: the view's own display
		expect(scene().state().fx_display.has_value()).to_be_false();
		PerformanceRig::pad(0, 4, 0);
	});

	it("shows an outside write to a quantized stutter column's param as a number, as main's refresh did", _ {
		PerformanceRig rig;
		{
			const deluge::project::LaneWriteScope seed{deluge::project::LaneWrite::Fresh}; // the spec's seed
			deluge::model::changeEffects(*rig.f.song->live.master_channel.effectsOwner(), [](deluge::effects::EffectStates& e) { e.stutter.quantized = true; });
		}
		PerformanceRig::pad(kStutterColumn, 7, 127);
		expect(std::string{scene().present_display().value}).to_equal("64ths"); // the pad's own display
		const auto stutter = scene().state().layout[kStutterColumn].param;
		expect(stutter.has_value()).to_be_true();
		if (stutter) {
			expect(performanceViewShowsParam(*stutter, 20)).to_be_true();
			expect(std::string{scene().present_display().value})
			    .to_equal(std::to_string(deluge::ports::host_ports().performance->display_value(*stutter, 20)));
		}
		PerformanceRig::pad(kStutterColumn, 7, 0);
	});

	it("goes back on the peek's KEYBOARD release with SHIFT held, as main's release arm tests no SHIFT", _ {
		PerformanceRig rig;
		performanceViewOpenedByKeyboard();
		AudioEngine::audioSampleTimer += 20 * 44;
		PerformanceRig::tick();
		deluge::ui::test::root_input::button(deluge::ui::shell::ButtonId::Shift, true);
		AudioEngine::audioSampleTimer += 2000 * 44;
		PerformanceRig::tick();
		deluge::ui::test::root_input::button(deluge::ui::shell::ButtonId::Keyboard, false);
		AudioEngine::audioSampleTimer += 20 * 44;
		PerformanceRig::tick();
		deluge::ui::test::root_input::button(deluge::ui::shell::ButtonId::Shift, false);
		expect(deluge::ui::scenes::spec::app_root_is(deluge::ui::scenes::root_kind::kPerformance)).to_be_false();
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
