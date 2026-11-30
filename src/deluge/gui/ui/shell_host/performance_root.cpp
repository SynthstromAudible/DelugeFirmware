/// @file
/// @brief What the performance view leaves to the session or arranger beneath it, run as `PerformanceView`'s arms run
///        it; its transitions out deferred to `dispatchPerformanceRootOpens`, after the scene's turn.

#include "ui/scenes/bind/ports/performance_root.h"
#include "base/notify/dirty_set.h"
#include "gui/l10n/l10n.h"
#include "gui/l10n/strings.h"
#include "gui/ui/shell_host/shell_host.h"
#include "gui/ui/shell_runtime.h"
#include "gui/ui/ui.h"
#include "gui/ui_timer_manager.h"
#include "gui/views/arranger_view.h"
#include "gui/views/automation_view.h"
#include "gui/views/session_view.h"
#include "gui/views/view.h"
#include "hid/buttons.h"
#include "hid/display/display.h"
#include "hid/led/indicator_leds.h"
#include "hid/led/pad_leds.h"
#include "model/action/action.h"
#include "model/action/action_logger.h"
#include "model/song/song.h"
#include "playback/mode/arrangement.h"
#include "playback/mode/session.h"
#include "playback/playback_handler.h"
#include "processing/engines/audio_engine.h"
#include "util/menu_entry.h"

#include <cstring>
#include <optional>
#include <utility>

namespace deluge::gui::shell_host {
namespace {

/// Is the song in the arranger, which the performance view was entered from?
bool in_arranger() {
	return currentSong->persistentView.lastClipInstanceEnteredStartPos != -1;
}

class HostPerformanceRoot final : public deluge::ui::scenes::bind::PerformanceRoot {
public:
	void render_sidebar(deluge::ui::scenes::bind::SidebarImage& out) override {
		// One image kept across renders: the VU meter redraws its columns only when the level moved
		// (`View::potentiallyRenderVUMeter`), leaving the last drawing in place otherwise.
		uint8_t occupancy[kDisplayHeight][kDisplayWidth + kSideBarWidth]{};
		with_legacy_timer([&] {
			if (in_arranger()) {
				arrangerView.renderSidebar(0xFFFFFFFFu, image_, occupancy);
			}
			else {
				sessionView.renderSidebar(0xFFFFFFFFu, image_, occupancy);
			}
		});
		for (int32_t y = 0; y < kDisplayHeight; y++) {
			for (int32_t c = 0; c < kSideBarWidth; c++) {
				const RGB& pad = image_[y][kDisplayWidth + c];
				out[static_cast<size_t>(c)][static_cast<size_t>(y)] = {pad.r, pad.g, pad.b};
			}
		}
	}

	[[nodiscard]] bool sidebar_pad_leaves(uint8_t x, uint8_t y) const override {
		return sidebar_pads_taken() && !in_arranger()
		       && currentSong->persistentView.sessionLayout != SessionLayoutType::SessionLayoutTypeRows
		       && x != kDisplayWidth && (y == GridMode::GREEN || y == GridMode::BLUE);
	}

	void sidebar_pad(uint8_t x, uint8_t y, bool on) override {
		// `PerformanceView::padAction`'s sidebar arm.
		if (!sidebar_pads_taken()) {
			return;
		}
		with_legacy_timer([&] { sidebar_pad_now(x, y, on); });
	}

	/// @brief `PerformanceView::graphicsRoutine`: the compressor's LEDs, the sidebar's VU meter (redrawn through the
	///        scene's frame), the launch countdown popup and the launch playhead, as the session draws them.
	void graphics_routine() {
		sessionView.potentiallyUpdateCompressorLEDs();
		if (!(in_arranger() && arrangerView.getClipForSelection()) && view.knobFocus().vu_meter
		    && (view.knobMode() == 0 || view.vuMeterRendered())) {
			deluge::base::notify::raise(deluge::base::notify::Dirty::GridSidebar);
			deluge::gui::ui::ShellRuntime::armTickSoon();
		}
		const bool really_no_tick_square =
		    !playbackHandler.isEitherClockActive() || currentUIMode == UI_MODE_EXPLODE_ANIMATION
		    || currentUIMode == UI_MODE_IMPLODE_ANIMATION || in_arranger() || !session.launchEventAtSwungTickCount;
		int32_t sixteenth_notes_remaining = 0;
		if (!really_no_tick_square) {
			sixteenth_notes_remaining = sessionView.displayLoopsRemainingPopup();
		}
		sessionView.potentiallyRenderClipLaunchPlayhead(really_no_tick_square, sixteenth_notes_remaining);
	}

	/// @brief `PerformanceView::timerCallback`, when the deadline the session or arranger set has passed: their own
	///        `timerCallback` (a section pad's hold opening its repeats editor, the record-arming blink).
	void run_due_timer() {
		if (!legacy_deadline_ || static_cast<int32_t>(AudioEngine::audioSampleTimer - *legacy_deadline_) < 0) {
			return;
		}
		legacy_deadline_.reset();
		with_legacy_timer([] {
			if (in_arranger()) {
				(void)arrangerView.timerCallback();
			}
			else {
				(void)sessionView.timerCallback();
			}
		});
	}

	/// @return Milliseconds until the session's or arranger's own timer is due, or -1 with none set.
	[[nodiscard]] int32_t legacy_timer_ms() const {
		if (!legacy_deadline_) {
			return -1;
		}
		const int32_t samples = static_cast<int32_t>(*legacy_deadline_ - AudioEngine::audioSampleTimer);
		return samples <= 0 ? 0 : (samples + 43) / 44;
	}

	/// @brief A session or arranger arm run under the performance view, the `UI_SPECIFIC` timer it sets or unsets taken
	///        as theirs: legacy forwarded its whole timer to them, but here the timer is the shell's, so their deadline
	///        is kept apart (`run_due_timer`) and the shell's put back.
	template <typename F>
	void with_legacy_timer(F&& arm) {
		Timer& timer = uiTimerManager.getTimer(TimerName::UI_SPECIFIC);
		const Timer before = timer;
		arm();
		if (timer.active != before.active || timer.triggerTime != before.triggerTime) {
			if (timer.active) {
				legacy_deadline_ = timer.triggerTime;
			}
			else {
				legacy_deadline_.reset();
			}
			timer = before;
			deluge::gui::ui::ShellRuntime::armTickSoon();
		}
	}

	void sidebar_pad_now(uint8_t x, uint8_t y, bool on) {
		if (in_arranger()) {
			if (x == kDisplayWidth) {
				arrangerView.handleStatusPadAction(y, on, getRootUI());
			}
			else {
				arrangerView.handleAuditionPadAction(y, on, getRootUI());
			}
			return;
		}
		if (currentSong->persistentView.sessionLayout == SessionLayoutType::SessionLayoutTypeRows) {
			sessionView.padAction(x, y, on);
			return;
		}
		if (x == kDisplayWidth) {
			sessionView.gridHandlePads(x, y, on);
		}
		else if (y == GridMode::GREEN || y == GridMode::BLUE) {
			pending_ = Open::SESSION_GRID;
			grid_pad_ = {x, y, on};
		}
	}

	void select_turn(int8_t offset) override {
		if (in_arranger()) {
			arrangerView.selectEncoderAction(offset);
		}
		else {
			sessionView.selectEncoderAction(offset);
		}
	}

	void vertical_turn(int8_t offset) override {
		if (in_arranger()) {
			(void)arrangerView.verticalEncoderAction(offset);
		}
		else {
			(void)sessionView.verticalEncoderAction(offset);
		}
	}

	void session_button(bool on, bool record_held) override {
		// `PerformanceView::buttonAction`'s SESSION_VIEW arm.
		const bool was_active = session_active_;
		session_active_ = on;
		if (on) {
			session_used_ = false;
			if (record_held && !playbackHandler.playbackState) {
				Buttons::recordButtonPressUsedUp = true;
				Action* action = actionLogger.getNewAction(ActionType::ARRANGEMENT_RECORD);
				arrangerView.xScrollWhenPlaybackStarted = currentSong->persistentView.xScroll[NAVIGATION_ARRANGEMENT];
				if (action != nullptr) {
					action->posToClearArrangementFrom = arrangerView.xScrollWhenPlaybackStarted;
				}
				currentSong->clearArrangementBeyondPos(arrangerView.xScrollWhenPlaybackStarted, action);
				const Error error =
				    currentSong->placeFirstInstancesOfActiveClips(arrangerView.xScrollWhenPlaybackStarted);
				if (error != Error::NONE) {
					display->displayError(error);
					return;
				}
				playbackHandler.recording = RecordingMode::ARRANGEMENT;
				playbackHandler.setupPlaybackUsingInternalClock();
				arrangement.playbackStartedAtPos = arrangerView.xScrollWhenPlaybackStarted;
				indicator_leds::blinkLed(IndicatorLED::RECORD, 255, 1);
				indicator_leds::blinkLed(IndicatorLED::SESSION_VIEW, 255, 1);
				session_used_ = true;
			}
			return;
		}
		if ((currentUIMode == UI_MODE_NONE || isUIModeActive(UI_MODE_STUTTERING)) && was_active && !session_used_
		    && !sessionView.gridFirstPadActive()) {
			if (playbackHandler.recording == RecordingMode::ARRANGEMENT) {
				currentSong->endInstancesOfActiveClips(playbackHandler.getActualArrangementRecordPos());
				currentSong->resumeClipsClonedForArrangementRecording();
				playbackHandler.recording = RecordingMode::OFF;
				view.setModLedStates();
				playbackHandler.setLedStates();
			}
			session_used_ = false;
		}
	}

	void end_save_load_hold() override {
		exitUIMode(UI_MODE_HOLDING_SAVE_BUTTON);
		exitUIMode(UI_MODE_HOLDING_LOAD_BUTTON);
	}

	[[nodiscard]] bool holding_save() const override { return isUIModeActive(UI_MODE_HOLDING_SAVE_BUTTON); }
	[[nodiscard]] bool holding_load() const override { return isUIModeActive(UI_MODE_HOLDING_LOAD_BUTTON); }

	void show_root_note_and_scale() override { currentSong->displayCurrentRootNoteAndScaleName(); }

	[[nodiscard]] bool clip_may_leave() const override {
		return (currentUIMode == UI_MODE_NONE || isUIModeActive(UI_MODE_STUTTERING))
		       && playbackHandler.recording != RecordingMode::ARRANGEMENT;
	}

	void to_view_for_clip() override {
		if (!in_arranger()) {
			pending_ = Open::CLIP;
		}
	}

	void leave() override { pending_ = Open::LEAVE; }

	void open_menu() override {
		if (playbackHandler.recording == RecordingMode::ARRANGEMENT) {
			display->displayPopup(deluge::l10n::get(deluge::l10n::String::STRING_FOR_RECORDING_TO_ARRANGEMENT));
			return;
		}
		pending_ = Open::MENU;
	}

	void dispatch() {
		const Open open = std::exchange(pending_, Open::NONE);
		switch (open) {
		case Open::CLIP:
			sessionView.transitionToViewForClip(); // may fail with no current clip, as legacy's may
			break;
		case Open::LEAVE:
			if (in_arranger()) {
				changeRootUI(automationView.onArrangerView ? static_cast<RootUI*>(&automationView)
				                                           : static_cast<RootUI*>(&arrangerView));
			}
			else {
				changeRootUI(&sessionView);
			}
			break;
		case Open::MENU:
			(void)deluge::gui::ui::openMenu(/*clip=*/nullptr, /*sourceIndex=*/0, /*performanceView=*/true,
			                                /*sessionOrArrangerRoot=*/false, /*sessionViewRoot=*/false,
			                                /*kitGlobalFx=*/false);
			break;
		case Open::SESSION_GRID:
			changeRootUI(&sessionView);
			sessionView.gridHandlePads(grid_pad_.x, grid_pad_.y, grid_pad_.on);
			break;
		case Open::NONE:
			break;
		}
	}

private:
	/// @return Whether the sidebar's pads are the view's now: not under the VU meter, which takes them
	///         (`PerformanceView::padAction`'s guard), and not under a menu, which hands every pad on: a grid-mode
	///         pad's transition there would wait for the menu to close.
	[[nodiscard]] static bool sidebar_pads_taken() {
		return !(view.knobFocus().vu_meter && view.knobMode() == 0) && getCurrentUI() == getRootUI();
	}

	enum class Open : uint8_t { NONE, CLIP, LEAVE, MENU, SESSION_GRID };
	struct GridPad {
		uint8_t x = 0;
		uint8_t y = 0;
		bool on = false;
	};
	Open pending_ = Open::NONE;
	GridPad grid_pad_{};
	bool session_active_ = false;
	RGB image_[kDisplayHeight][kDisplayWidth + kSideBarWidth]{};
	std::optional<uint32_t> legacy_deadline_; ///< the session's or arranger's own `UI_SPECIFIC` deadline, in samples
	bool session_used_ = false;
};

HostPerformanceRoot& host_performance_root() {
	static HostPerformanceRoot host;
	return host;
}

} // namespace

deluge::ui::scenes::bind::PerformanceRoot& performance_root() {
	return host_performance_root();
}

void dispatchPerformanceRootOpens() {
	host_performance_root().dispatch();
}

void performanceRootGraphicsRoutine() {
	host_performance_root().graphics_routine();
}

void performanceRootTimer() {
	host_performance_root().run_due_timer();
}

int32_t performanceRootTimerMs() {
	return host_performance_root().legacy_timer_ms();
}

} // namespace deluge::gui::shell_host
