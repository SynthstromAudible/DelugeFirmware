#include "app/entry.h"

#include "app/app.h"
#include "app/composition.h"
#include "app/rearm.h"
#include "board_config.h"      // PLACE_SDRAM_DATA
#include "definitions_cxx.hpp" // kNumBytesInColUpdateMessage
#include "gui/ui/root_knobs.h"
#include "gui/ui/shell_clock.h" // SampleClockMs
#include "gui/ui/shell_host_ui.h"
#include "gui/ui/shell_runtime.h"
#include "gui/ui/ui.h"
#include "gui/ui_timer_manager.h"
#include "hid/button.h"
#include "hid/buttons.h"
#include "hid/display/screensaver.h"
#include "hid/encoder_input.h"
#include "hid/led/indicator_leds.h"
#include "hid/matrix/matrix_driver.h"
#include "libdeluge/app.h" // DELUGE_WAKE_*
#include "libdeluge/control_surface.h"
#include "libdeluge/tier.h"
#include "model/settings/runtime_feature_settings.h"
#include "processing/engines/audio_engine.h"
#include "processing/stem_export/stem_export.h"
#include "runtime/app_loop.h"
#include "ui/shell/profile.h"
#include "ui/shell/profiles/deluge.h" // kGraphicsRoutineMs
#include "ui/shell/shell.h"

import std;

namespace {

/// @brief The "ui" job's id in the app loop.
deluge::runtime::JobId& ui_job() {
	PLACE_SDRAM_DATA static deluge::runtime::JobId id = deluge::runtime::kNoJob;
	return id;
}

/// @brief The job: a pass on the shell's clock, then the loop asked for the next.
void run_ui_pass() {
	const uint32_t in_ms = deluge_app_ui_pass(deluge::gui::ui::shellRuntime().nowMs());
	if (in_ms != 0) {
		deluge::runtime::appLoop.requestAt(ui_job(), deluge::runtime::nowUs() + deluge::runtime::Micros{in_ms} * 1000);
	}
}

/// @brief The "ui tick" job's id in the app loop.
deluge::runtime::JobId& ui_tick_job() {
	PLACE_SDRAM_DATA static deluge::runtime::JobId id = deluge::runtime::kNoJob;
	return id;
}

/// @brief The audio sample the hosts' graphics routine next runs after; none before `start_graphics_routine`.
std::optional<uint32_t>& next_graphics_sample() {
	PLACE_SDRAM_DATA static std::optional<uint32_t> at;
	return at;
}

/// @brief The delay before the tick job runs for something due @p samples on the audio sample clock: the samples in
///        microseconds at the sample rate, at least 1 ms (a zero delay is a busy loop) and at most 100 ms (waking early
///        is always safe: the job asks again).
deluge::runtime::Micros tick_delay_us(int32_t samples) {
	constexpr float kUsPerSample = 1'000'000.0f / static_cast<float>(kSampleRate);
	const float us = std::clamp(static_cast<float>(samples) * kUsPerSample, 1'000.0f, 100'000.0f);
	return static_cast<deluge::runtime::Micros>(us);
}

/// @brief The hosts' tick, as its own job: the current UI's `timerCallback`, which ticks the shell with what surrounds
///        it, when the shell's wake is due; then its graphics routine every `kGraphicsRoutineMs`, while the pads'
///        output has room for a column, as the main loop ran it. Then the job asks for its next run, the earlier of the
///        two.
void run_ui_tick() {
	const std::optional<uint32_t> next = deluge::app::tick_ui();
	if (next.has_value()) {
		deluge::runtime::appLoop.requestAt(
		    ui_tick_job(),
		    deluge::runtime::nowUs() + tick_delay_us(static_cast<int32_t>(*next - AudioEngine::audioSampleTimer)));
	}
}

/// @brief What a wake asks of the scheduler: the tick job, when the wake falls due. From the audio tier (a render's
///        alert asks for a tick), `requestAt` is not allowed: the job runs next pass and asks for its own deadline
///        then.
void request_ui_tick(uint32_t /*in_ms*/) {
	if (ui_tick_job() == deluge::runtime::kNoJob) {
		return;
	}
	if (deluge_tier_current() != DELUGE_TIER_INTERACTION) {
		deluge::runtime::appLoop.request(ui_tick_job());
		return;
	}
	const std::optional<uint32_t> wake = deluge::gui::ui::ShellRuntime::wakeSample();
	const int32_t samples = wake.has_value() ? static_cast<int32_t>(*wake - AudioEngine::audioSampleTimer) : 0;
	deluge::runtime::appLoop.requestAt(ui_tick_job(), deluge::runtime::nowUs() + tick_delay_us(samples));
}

/// @brief The pass's tick: input fed this pass asks for the hosts' tick, which runs in its own job after the jobs that
///        settle what the tick reads of the input (a press's legacy effects), as it did under legacy's timer.
std::optional<uint32_t> host_tick(deluge::ui::shell::Shell& /*shell*/, uint32_t /*now_ms*/, bool fed) {
	if (fed) {
		deluge::gui::ui::ShellRuntime::armTickSoon();
	}
	return std::nullopt;
}

/// @brief What legacy still reads of the board, kept as its input handlers kept it: the held buttons, pads and SHIFT
///        (`Buttons`, `MatrixDriver`), a touch for the screensaver legacy runs under a root view, and SHIFT's LED.
void observe_board(const DelugeInputEvent& event) {
	if (event.kind != DELUGE_EVENT_NO_PRESSES) {
		deluge::hid::display::Screensaver::noteActivity();
	}
	if (event.kind == DELUGE_EVENT_ENCODER) {
		return;
	}
	if (event.kind == DELUGE_EVENT_PAD) {
		matrixDriver.noteBoardPad(event.x, event.y, event.value);
	}
	else if (event.kind == DELUGE_EVENT_NO_PRESSES) {
		matrixDriver.noteNoPresses();
	}
	Buttons::noteBoardEvent(event);
	if (Buttons::shiftHasChanged()
	    && runtimeFeatureSettings.get(RuntimeFeatureSettingType::LightShiftLed) == RuntimeFeatureStateToggle::On) {
		indicator_leds::setLedState(indicator_leds::LED::SHIFT, Buttons::isShiftButtonPressed());
	}
}

/// @brief While a song load has taken every legacy UI down, the board is the load's, as main's dispatch had it: LOAD
///        and SELECT answer the load, a select turn sets the armed swap's loops, and every other press has its global
///        handling (`Buttons::buttonAction`, `interpretEncoders`). Nothing ticks the shell then, and no scene may read
///        the song, so none of it is lowered; the shell's held buttons still follow the board, unrouted.
bool take_load_window(deluge::ui::shell::Shell& shell, uint32_t now_ms) {
	if (!uiStackEmpty()) {
		return false;
	}
	const deluge::ui::shell::BoardProfile& profile = shell.lowering().profile();
	DelugeInputEvent ev;
	while (deluge_control_poll_event(&ev)) {
		switch (ev.kind) {
		case DELUGE_EVENT_PAD:
			deluge::hid::display::Screensaver::noteActivity();
			matrixDriver.padAction(ev.x, ev.y, ev.value);
			if (ev.value != 0) {
				Buttons::ignoreCurrentShiftForSticky();
			}
			break;
		case DELUGE_EVENT_BUTTON: {
			deluge::hid::display::Screensaver::noteActivity();
			const size_t i = (static_cast<size_t>(ev.y) * profile.button_cols) + ev.x;
			if (ev.x < profile.button_cols && i < profile.button_by_matrix.size()) {
				shell.lowering().note_routed_button(profile.button_by_matrix[i], ev.value != 0, now_ms);
			}
			Buttons::buttonAction(deluge::hid::button::fromXY(ev.x, ev.y), ev.value != 0);
			break;
		}
		case DELUGE_EVENT_NO_PRESSES:
			matrixDriver.noPressesHappening();
			Buttons::noPressesHappening();
			break;
		default:
			break;
		}
	}
	if (Buttons::shiftHasChanged()
	    && runtimeFeatureSettings.get(RuntimeFeatureSettingType::LightShiftLed) == RuntimeFeatureStateToggle::On) {
		indicator_leds::setLedState(indicator_leds::LED::SHIFT, Buttons::isShiftButtonPressed());
	}
	(void)deluge::hid::encoders::interpretEncoders();
	return true;
}

} // namespace

extern "C" uint32_t deluge_app_ui_pass(uint32_t now_ms) {
	deluge::app::App& app = deluge::app::legacy_app();
	const std::optional<uint32_t> deadline = app.ui_pass(now_ms);
	return deluge::app::rearm_in_ms(deadline, now_ms, app.shell().lowering().sd_busy()).value_or(0);
}

namespace deluge::app {

void register_ui_job() {
	ui_job() = deluge::runtime::appLoop.add("ui", &run_ui_pass, deluge::runtime::kNever,
	                                        DELUGE_WAKE_INPUT | DELUGE_WAKE_ENCODERS);
	take_input_from_board();
}

void take_input_from_board() {
	legacy_app().set_tick(&host_tick);
	legacy_app().set_board_observer(&observe_board);
	legacy_app().set_board_host(&take_load_window);
	legacy_app().set_exporting([] { return stemExport.processStarted; });
	deluge::gui::ui::ShellRuntime::setPassDrivesInput(true);
	// The root views' claims and knob presentation, which their legacy hosts ran around the shell.
	legacy_app().shell().set_reads_board(true);
	legacy_app().knobs().set_root_presentation(&deluge::gui::ui::root_knobs::presentation());
	legacy_app().shell().set_host_forwards(&deluge::gui::ui::guestForwards());
	// No legacy input handler runs `Buttons::buttonAction`'s tail now: the global controls do.
	legacy_app().controls().set_host_runs_tail(false);
}

std::optional<uint32_t> tick_ui() {
	using deluge::gui::ui::ShellRuntime;
	uiTimerManager.routine();
	if (ShellRuntime::takeDueWake()) {
		(void)getCurrentUI()->timerCallback();
	}
	const uint32_t now = AudioEngine::audioSampleTimer;
	std::optional<uint32_t>& graphics = next_graphics_sample();
	if (graphics.has_value() && static_cast<int32_t>(now - *graphics) > 0) {
		if (deluge_control_pad_output_space() > kNumBytesInColUpdateMessage) {
			getCurrentUI()->graphicsRoutine();
		}
		graphics = now + (deluge::ui::shell::kGraphicsRoutineMs * deluge::gui::ui::SampleClockMs::kSamplesPerMs);
	}
	std::optional<uint32_t> next = graphics;
	if (const std::optional<uint32_t> wake = ShellRuntime::wakeSample();
	    wake.has_value() && (!next.has_value() || static_cast<int32_t>(*wake - *next) < 0)) {
		next = wake;
	}
	return next;
}

deluge::runtime::JobId register_ui_tick_job() {
	ui_tick_job() = deluge::runtime::appLoop.add("ui tick", &run_ui_tick, deluge::runtime::kNever, 0);
	deluge::gui::ui::ShellRuntime::setWakeRequest(&request_ui_tick);
	return ui_tick_job();
}

void start_graphics_routine(uint32_t in_ms) {
	const uint32_t samples = in_ms * deluge::gui::ui::SampleClockMs::kSamplesPerMs;
	next_graphics_sample() = AudioEngine::audioSampleTimer + samples;
	deluge::runtime::appLoop.requestAt(ui_tick_job(),
	                                   deluge::runtime::nowUs() + tick_delay_us(static_cast<int32_t>(samples)));
}

void hand_input_to_legacy() {
	deluge::gui::ui::ShellRuntime::setPassDrivesInput(false);
	deluge::gui::ui::ShellRuntime::setWakeRequest(nullptr);
	legacy_app().shell().set_reads_board(false);
	legacy_app().knobs().set_root_presentation(nullptr);
	legacy_app().shell().set_host_forwards(nullptr);
	legacy_app().set_board_host(nullptr);
	legacy_app().set_exporting(nullptr);
	legacy_app().set_board_observer(nullptr);
	legacy_app().controls().set_host_runs_tail(true);
}

} // namespace deluge::app
