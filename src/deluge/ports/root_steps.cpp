/// @file
/// @brief The host's half of the root views' steps (`bind::RootSteps`), on the state the host still keeps for them.

#include "ports/root_steps.h"
#include "base/notify/dirty_set.h"
#include "gui/ui/legacy_ui_modes.h"
#include "gui/ui/root_knobs.h"
#include "gui/ui/shell_runtime.h"
#include "gui/views/arranger_root.h"
#include "gui/views/automation_root.h"
#include "hid/display/oled.h"
#include "hid/led/indicator_leds.h"
#include "hid/led/pad_leds.h"
#include "model/clip/clip.h"
#include "model/clip/instrument_clip.h"
#include "model/song/song.h"
#include "playback/mode/arrangement.h"
#include "playback/mode/playback_mode.h"
#include "playback/playback_handler.h"
#include "ports/knob_focus.h"
#include "ports/root_views.h"
#include "ports/view.h"
#include "ui/scenes/bind/ports/root_steps.h"
#include "ui/scenes/bind/ports/root_views.h"
#include "ui/scenes/root_kinds.h"

namespace deluge::ports {
namespace {

class HostRootSteps final : public deluge::ui::scenes::bind::RootSteps {
public:
	void session_focus(bool clip_held) override {
		// `SessionView::opened` and `focusRegained`'s statements on the shared state
		if (playbackHandler.playbackState != 0 && currentPlaybackMode == &arrangement) {
			PadLEDs::skipGreyoutFade();
		}
		for (const IndicatorLED led : {IndicatorLED::CROSS_SCREEN_EDIT, IndicatorLED::SCALE_MODE, IndicatorLED::BACK}) {
			indicator_leds::setLedState(led, false);
		}
		if (!clip_held) {
			focus_knobs_on(currentSong);
		}
		if (currentSong != nullptr) {
			currentSong->persistentView.lastClipInstanceEnteredStartPos = -1;
		}
	}

	void session_frame() override {
		updateCompressorLeds();
		gui::ui::root_knobs::send_vu_meter_if_changed();
		// `displayPotentialTempoChange`: the screen redrawn when the tempo it shows has moved.
		if (const float tempo = playbackHandler.calculateBPM(playbackHandler.getTimePerInternalTickFloat());
		    tempo != shown_tempo_) {
			shown_tempo_ = tempo;
			base::notify::raise(base::notify::Dirty::Oled);
			gui::ui::ShellRuntime::armTickSoon();
		}
	}

	void arranger_focus(bool instance_held) override {
		automation_context_from(deluge::ui::scenes::bind::AutomationEntry::From::CLIP);
		if (!instance_held) {
			focus_knobs_on(currentSong);
		}
		indicator_leds::setLedState(IndicatorLED::BACK, false);
		indicator_leds::setLedState(IndicatorLED::SCALE_MODE, false);
		indicator_leds::setLedState(IndicatorLED::KEYBOARD, false);
		currentSong->persistentView.lastClipInstanceEnteredStartPos = 0;
	}

	void arranger_frame_begin(bool song_screen_rendered) override {
		if (song_screen_rendered) {
			// The scene's screen, which that render does not draw, shows the tempo so too.
			const float tempo = playbackHandler.calculateBPM(playbackHandler.getTimePerInternalTickFloat());
			if (tempo != arranger_tempo_) {
				base::notify::raise(base::notify::Dirty::Oled);
				gui::ui::ShellRuntime::armTickSoon();
			}
			arranger_tempo_ = tempo;
		}
		updateCompressorLeds();
		gui::ui::root_knobs::send_vu_meter_if_changed();
	}

	void arranger_tempo_readout(bool holding_instance_alone) override {
		if (!deluge::ports::view::current_is(deluge::ui::scenes::root_kind::kArranger) || holding_instance_alone
		    || deluge::hid::display::OLED::isPermanentPopupPresent()) {
			return;
		}
		if (const float tempo = playbackHandler.calculateBPMForDisplay(); std::abs(tempo - arranger_tempo_) > 0.5f) {
			arranger_tempo_ = tempo;
			base::notify::raise(base::notify::Dirty::Oled);
			gui::ui::ShellRuntime::armTickSoon();
		}
	}

	void keyboard_focus() override {
		// `InstrumentClipMinder::focusRegained`'s statements on the shared state; the KEYBOARD and minder LEDs, and
		// the layout made valid for the clip, are the scene's.
		focus_knobs_on(getCurrentInstrumentClip());
		gui::ui::exit_midi_transpose_scale_mode_if_idle();
	}

	void audio_clip_focus() override {
		// `AudioClipView::opened` and `focusRegained`'s statements on the shared state. TRIPLETS goes out: `main`'s
		// `View::focusRegained` sets it only for a timeline view, and an audio clip is never in triplets view.
		::Clip* const clip = getCurrentClip();
		if (clip != nullptr) {
			clip->onAutomationClipView = false;
		}
		indicator_leds::setLedState(IndicatorLED::TRIPLETS, false);
		focus_knobs_on(clip);
	}

private:
	/// The tempo the session's resting screen last showed (`SessionView::lastDisplayedTempo`).
	float shown_tempo_ = 0;
	/// The tempo the arranger's song screen last showed.
	float arranger_tempo_ = 0;
};

} // namespace

deluge::ui::scenes::bind::RootSteps& root_steps() {
	static HostRootSteps steps;
	return steps;
}

} // namespace deluge::ports
