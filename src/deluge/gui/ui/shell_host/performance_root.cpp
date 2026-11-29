/// @file
/// @brief What the performance view leaves to the session or arranger beneath it, run as `PerformanceView`'s arms run
///        it; its transitions out deferred to `dispatchPerformanceRootOpens`, after the scene's turn.

#include "ui/scenes/bind/ports/performance_root.h"
#include "gui/l10n/l10n.h"
#include "gui/l10n/strings.h"
#include "gui/ui/shell_host/shell_host.h"
#include "gui/ui/ui.h"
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
#include "playback/playback_handler.h"
#include "util/menu_entry.h"

#include <cstring>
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
		RGB image[kDisplayHeight][kDisplayWidth + kSideBarWidth]{};
		uint8_t occupancy[kDisplayHeight][kDisplayWidth + kSideBarWidth]{};
		if (in_arranger()) {
			arrangerView.renderSidebar(0xFFFFFFFFu, image, occupancy);
		}
		else {
			sessionView.renderSidebar(0xFFFFFFFFu, image, occupancy);
		}
		for (int32_t y = 0; y < kDisplayHeight; y++) {
			for (int32_t c = 0; c < kSideBarWidth; c++) {
				const RGB& pad = image[y][kDisplayWidth + c];
				out[static_cast<size_t>(c)][static_cast<size_t>(y)] = {pad.r, pad.g, pad.b};
			}
		}
	}

	[[nodiscard]] bool sidebar_pad_leaves(uint8_t x, uint8_t y) const override {
		return !in_arranger() && currentSong->persistentView.sessionLayout != SessionLayoutType::SessionLayoutTypeRows
		       && x != kDisplayWidth && (y == GridMode::GREEN || y == GridMode::BLUE);
	}

	void sidebar_pad(uint8_t x, uint8_t y, bool on) override {
		// `PerformanceView::padAction`'s sidebar arm.
		if (view.knobFocus().vu_meter && view.knobMode() == 0) {
			return;
		}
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
	enum class Open : uint8_t { NONE, CLIP, LEAVE, MENU, SESSION_GRID };
	struct GridPad {
		uint8_t x = 0;
		uint8_t y = 0;
		bool on = false;
	};
	Open pending_ = Open::NONE;
	GridPad grid_pad_{};
	bool session_active_ = false;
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

} // namespace deluge::gui::shell_host
