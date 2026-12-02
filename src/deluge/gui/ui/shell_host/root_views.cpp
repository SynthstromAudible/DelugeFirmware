#include "gui/ui/root_ui.h"
#include "gui/ui/shell_host/shell_host.h"
#include "gui/ui/song_browsers.h"
#include "gui/ui/song_menus.h"
#include "gui/ui/ui.h"
#include "gui/ui_timer_manager.h"
#include "gui/views/arranger_view.h"
#include "gui/views/automation_view.h"
#include "gui/views/instrument_clip_view.h"
#include "gui/views/performance_root.h"
#include "gui/views/session_root.h"
#include "gui/views/view.h"
#include "hid/led/indicator_leds.h"
#include "model/clip/audio_clip.h"
#include "model/clip/clip.h"
#include "model/clip/clip_minder.h"
#include "model/song/song.h"
#include "ui/scenes/audio_clip/audio_clip_scene.h"
#include "ui/scenes/bind/ports/session_edits.h"
#include "util/menu_entry.h"
#include "util/sound_menu_open.h"

#include <utility>

namespace deluge::gui::shell_host {
namespace {

/// The other root views and the menu, each reached as the audio clip view's own arm reaches it.
static_assert(deluge::ui::scenes::bind::kOverviewColumns == kDisplayWidth
              && deluge::ui::scenes::bind::kOverviewRows == kDisplayHeight);

class HostRootViews final : public deluge::ui::scenes::bind::RootViews {
public:
	void to_session_or_arranger() override { pending = Open::SESSION_OR_ARRANGER; }
	void to_automation() override { pending = Open::AUTOMATION; }
	void to_instrument_clip() override { pending = Open::INSTRUMENT_CLIP; }

	[[nodiscard]] bool menu_shortcut_pad(uint8_t x, uint8_t y, bool on) override {
		return deluge::gui::ui::menuShortcutPadAction(x, y, on) != ActionResult::NOT_DEALT_WITH;
	}

	void next_audio_output(int8_t direction) override {
		::Clip* clip = getCurrentClip();
		if (clip != nullptr && clip->type == ClipType::AUDIO) {
			view.navigateThroughAudioOutputsForAudioClip(direction, static_cast<AudioClip*>(clip));
		}
	}

	void open_clip_menu() override { pending = Open::CLIP_MENU; }

	void to_clip_view(std::optional<deluge::project::ClipAddress> clip) override {
		pending = Open::CLIP_VIEW;
		pending_clip = clip;
	}
	void to_arranger() override { pending = Open::ARRANGER; }
	void to_arranger_holding(deluge::project::ClipAddress clip, uint8_t x, uint8_t y,
	                         const deluge::ui::scenes::bind::ArrangementPlacement& placed) override {
		pending = Open::ARRANGER_HOLDING;
		pending_clip = clip;
		held = Held{.x = x, .y = y, .placed = placed};
	}
	void to_performance() override { pending = Open::PERFORMANCE; }
	void open_song_menu() override { pending = Open::SONG_MENU; }

	void open_song_saver() override { pending = Open::SAVER; }
	void open_song_loader() override { pending = Open::LOADER; }
	void open_clear_song() override { pending = Open::CLEAR_SONG; }

	/// The view or UI a press asked for, which `dispatchRootViewOpens` opens after the tick.
	enum class Open : uint8_t {
		NONE,
		SESSION_OR_ARRANGER,
		AUTOMATION,
		INSTRUMENT_CLIP,
		CLIP_MENU,
		SAVER,
		LOADER,
		CLEAR_SONG,
		CLIP_VIEW,
		ARRANGER,
		ARRANGER_HOLDING,
		PERFORMANCE,
		SONG_MENU
	};
	Open pending = Open::NONE;
	/// The clip `CLIP_VIEW` enters (none: the current clip) and `ARRANGER_HOLDING` holds.
	std::optional<deluge::project::ClipAddress> pending_clip{};
	/// Where `ARRANGER_HOLDING`'s instance was placed and is held.
	struct Held {
		uint8_t x = 0;
		uint8_t y = 0;
		deluge::ui::scenes::bind::ArrangementPlacement placed{};
	};
	Held held{};

	void clip_shortcut_overview(deluge::ui::scenes::bind::OverviewPads& pads) override {
		RGB colours[kDisplayHeight][kDisplayWidth]{};
		deluge::gui::ui::clipShortcutsOverviewColours(colours);
		for (size_t y = 0; y < pads.size(); ++y) {
			for (size_t x = 0; x < pads[y].size(); ++x) {
				const RGB c = colours[y][x];
				pads[y][x] = {.r = c.r, .g = c.g, .b = c.b};
			}
		}
	}
};

HostRootViews& host_root_views() {
	// Constant-initialised, so it links as `.data` into SDRAM with the host's other port objects (`sdram_sections.x`).
	static constinit HostRootViews host;
	return host;
}

} // namespace

deluge::ui::scenes::bind::RootViews& root_views() {
	return host_root_views();
}

void sessionAsRoot() {
	changeRootUI(&sessionView);
}

void sessionToClipView(std::optional<deluge::project::ClipAddress> address) {
	if (!address) {
		sessionTransitionToViewForClip();
	}
	else if (::Clip* clip = currentSong->clipForId(address->clip_id); clip != nullptr) {
		sessionTransitionToViewForClip(clip);
	}
}

void updateCompressorLeds() {
	static int counter = 0;
	if (currentUIMode != UI_MODE_NONE) {
		return;
	}
	// The compressor view is the song's: the meter is the master compressor's.
	if (view.knobMode() == 4 && view.knobComp().editing) { // upper
		counter = (counter + 1) % 5;
		if (counter == 0) {
			indicator_leds::setMeterLevel(1,
			                              currentSong->live.master_channel.core().compressor().dsp().gain_reduction());
		}
	}
}

void sessionToArranger() {
	currentSong->persistentView.xZoomForReturnToSongView = currentSong->persistentView.xZoom[NAVIGATION_CLIP];
	currentSong->persistentView.xScrollForReturnToSongView = currentSong->persistentView.xScroll[NAVIGATION_CLIP];
	changeRootUI(&arrangerView);
}

void sessionToArrangerHolding(::Output& output, const deluge::ui::scenes::bind::ArrangementPlacement& placed, uint8_t x,
                              uint8_t y) {
	arrangerView.xPressed = x;
	arrangerView.yPressedEffective = y;
	arrangerView.yPressedActual = y;
	arrangerView.actionOnDepress = false;
	arrangerView.desiredLength = placed.length;
	arrangerView.originallyPressedClipActualLength = placed.length;
	arrangerView.press_instance(output, static_cast<deluge::project::InstanceId>(placed.instance_id));
	arrangerView.pressedClipInstanceXScrollWhenLastInValidPosition =
	    currentSong->persistentView.xScroll[NAVIGATION_ARRANGEMENT] + placed.later_by;
	arrangerView.pressedClipInstanceOutput = &output;
	arrangerView.pressedClipInstanceIsInValidPosition = true;

	currentUIMode = UI_MODE_HOLDING_ARRANGEMENT_ROW;

	arrangerView.repopulateOutputsOnScreen(false);
	arrangerView.putDraggedClipInstanceInNewPosition(&output);
	sessionToArranger();
}

void forgetRootViewOpens() {
	HostRootViews& host = host_root_views();
	host.pending = HostRootViews::Open::NONE;
	host.pending_clip.reset();
}

void dispatchRootViewOpens() {
	HostRootViews& host = host_root_views();
	const HostRootViews::Open open = std::exchange(host.pending, HostRootViews::Open::NONE);
	switch (open) {
	case HostRootViews::Open::SESSION_OR_ARRANGER:
		// `AudioClipView::buttonAction`'s SESSION short-press arm: its timer goes before the transition starts.
		uiTimerManager.unsetTimer(TimerName::UI_SPECIFIC);
		if (::RootUI* root = getRootUI(); root != nullptr) {
			if (ClipMinder* minder = root->toClipMinder(); minder != nullptr) {
				minder->transitionToArrangerOrSession();
			}
		}
		break;
	case HostRootViews::Open::AUTOMATION:
		changeRootUI(&automationView);
		break;
	case HostRootViews::Open::INSTRUMENT_CLIP:
		instrumentClipView.recalculateColours();
		changeRootUI(&instrumentClipView);
		break;
	case HostRootViews::Open::CLIP_MENU:
		// Site 5 of `gui/ui/menu_entry.cpp`'s table: an audio clip under a clip-minder root. The view drops its marker
		// once the menu is open, as `AudioClipView::buttonAction`'s SELECT arm does on `openMenu`'s success.
		if (deluge::gui::ui::openMenu(getCurrentClip(), /*sourceIndex=*/0, /*performanceView=*/false,
		                              /*sessionOrArrangerRoot=*/false, /*sessionViewRoot=*/false,
		                              /*kitGlobalFx=*/false)) {
			deluge::ui::scenes::audio_clip::audio_clip_scene().clip_menu_opened();
		}
		break;
	case HostRootViews::Open::SAVER:
		(void)deluge::gui::ui::openSongBrowser(deluge::gui::ui::SongBrowser::Save);
		break;
	case HostRootViews::Open::LOADER:
		(void)deluge::gui::ui::openSongBrowser(deluge::gui::ui::SongBrowser::Load);
		break;
	case HostRootViews::Open::CLEAR_SONG:
		(void)deluge::gui::ui::openSongMenu(deluge::gui::ui::SongMenu::ClearSong);
		break;
	case HostRootViews::Open::CLIP_VIEW:
		sessionToClipView(host.pending_clip);
		break;
	case HostRootViews::Open::ARRANGER:
		sessionToArranger();
		break;
	case HostRootViews::Open::ARRANGER_HOLDING:
		if (::Clip* clip = host.pending_clip ? currentSong->clipForId(host.pending_clip->clip_id) : nullptr;
		    clip != nullptr) {
			sessionToArrangerHolding(*clip->output, host.held.placed, host.held.x, host.held.y);
		}
		break;
	case HostRootViews::Open::SONG_MENU:
		// Site 2 of `gui/ui/menu_entry.cpp`'s table, as `SessionView::buttonAction`'s SELECT arm opens it.
		(void)deluge::gui::ui::openMenu(/*clip=*/nullptr, /*sourceIndex=*/0, /*performanceView=*/false,
		                                /*sessionOrArrangerRoot=*/true, /*sessionViewRoot=*/true,
		                                /*kitGlobalFx=*/false);
		break;
	case HostRootViews::Open::PERFORMANCE:
		performanceViewOpenedByKeyboard();
		changeRootUI(&performanceView);
		break;
	case HostRootViews::Open::NONE:
		break;
	}
	// The performance view's own transitions, asked for through its own port.
	dispatchPerformanceRootOpens();
}

} // namespace deluge::gui::shell_host
