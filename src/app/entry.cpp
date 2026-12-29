#include "app/entry.h"

#include "app/app.h"
#include "app/composition.h"
#include "app/rearm.h"
#include "app/remote_display.h"
#include "board_config.h"      // PLACE_SDRAM_DATA
#include "definitions_cxx.hpp" // kNumBytesInColUpdateMessage
#include "gui/ui/notify_drain.h"
#include "gui/ui/root_knobs.h"
#include "gui/ui/shell_clock.h" // SampleClockMs
#include "gui/ui/shell_host_ui.h"
#include "gui/ui/shell_root_view.h"
#include "gui/ui/shell_runtime.h"
#include "gui/ui/ui.h"
#include "io/midi/midi_engine.h"
#include "libdeluge/app.h" // DELUGE_WAKE_*
#include "libdeluge/control_surface.h"
#include "libdeluge/tier.h"
#include "ports/view.h"
#include "processing/engines/audio_engine.h"
#include "processing/stem_export/stem_export.h"
#include "runtime/app_loop.h"
#include "storage/load/song_loader.h"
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
///        settle what the tick reads of the input (a press's legacy effects), as it did under legacy's timer. Between
///        songs nothing ticks, and no scene may draw the song being replaced: the load's window routes the input at
///        once, as `main`'s dispatch did with every UI down.
std::optional<uint32_t> host_tick(deluge::ui::shell::Shell& shell, uint32_t now_ms, bool fed) {
	if (deluge::ports::view::between_songs()) {
		shell.route_input(now_ms);
		return std::nullopt;
	}
	if (fed) {
		deluge::gui::ui::ShellRuntime::armTickSoon();
	}
	return std::nullopt;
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
	// The board's input goes to the shell through the pass, as the firmware runs.
	legacy_app().set_tick(&host_tick);
	legacy_app().shell().set_load_window_hooks(
	    [](bool on) { deluge::storage::load::songLoader.loadButtonAction(on); },
	    [](int8_t delta) { deluge::storage::load::songLoader.armedSelectEncoderAction(delta); });
	legacy_app().set_exporting([] { return stemExport.processStarted; });
	// The root views' claims and knob presentation, which their legacy hosts ran around the shell.
	legacy_app().shell().set_reads_board(true);
	legacy_app().knobs().set_root_presentation(&deluge::gui::ui::root_knobs::presentation());
	legacy_app().shell().set_host_forwards(&deluge::gui::ui::guestForwards());
	// The remote display over MIDI SysEx shows the frames the shell sends.
	legacy_app().shell().set_mirror(&remote_display::show_frame);
	midiEngine.set_hid_handler(&remote_display::received);
	remote_display::register_job();
}

void tell_screen_redraw() {
	if (deluge::ports::view::take_screen_redraw()
	    && deluge::gui::ui::shellRuntime().currentHost() == deluge::gui::ui::Host::Root) {
		deluge::gui::ui::shellRootView.wholeScreenRendered();
	}
}

void register_pending_ui_job() {
	constexpr deluge::runtime::Micros kPeriodUs = 20'000;
	deluge::runtime::appLoop.add(
	    "pending UI",
	    [] {
		    // Before the pads' room is asked about: notices and playback edges (the count-in, the cull alert) are never
		    // held back by pad output, and the drain's ring is 16 deep, so a notice held long enough is lost.
		    drain_notifications();
		    // Room for two whole redraws, so a preset browsed fast does not flicker.
		    constexpr int32_t kRoom = (kNumBytesInMainPadRedraw + kNumBytesInSidebarRedraw) * 2;
		    if (deluge_control_pad_output_space() > kRoom) {
			    tell_screen_redraw();
		    }
	    },
	    kPeriodUs, 0);
}

std::optional<uint32_t> tick_ui() {
	using deluge::gui::ui::ShellRuntime;
	if (ShellRuntime::takeDueWake()) {
		deluge::gui::ui::tickCurrentHost();
	}
	const uint32_t now = AudioEngine::audioSampleTimer;
	std::optional<uint32_t>& graphics = next_graphics_sample();
	if (graphics.has_value() && static_cast<int32_t>(now - *graphics) > 0) {
		if (deluge_control_pad_output_space() > kNumBytesInColUpdateMessage) {
			deluge::gui::ui::runRootFrame();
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

} // namespace deluge::app
