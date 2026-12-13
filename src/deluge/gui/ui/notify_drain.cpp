#include "gui/ui/notify_drain.h"

#include "gui/l10n/l10n.h"
#include "gui/ui/root_ui.h"
#include "gui/ui/row_colours.h"
#include "gui/ui/shell_host/drum_selection.h"
#include "gui/ui/shell_host/shell_host.h"
#include "gui/ui/shell_host_ui.h"
#include "gui/ui/shell_runtime.h"
#include "gui/ui/song_menus.h"
#include "gui/ui/ui.h"
#include "gui/views/arranger_root.h"
#include "gui/views/automation_root.h"
#include "gui/views/instrument_clip_root.h"
#include "gui/views/instrument_clip_view.h"
#include "hid/display/display.h"
#include "hid/led/indicator_leds.h"
#include "hid/led/pad_leds.h"
#include "model/clip/audio_clip.h"
#include "model/song/song.h"
#include "playback/playback_handler.h"
#include "processing/engines/audio_engine.h"
#include "util/c_string.h"
#include "util/note_editor_open.h"
#include "util/notify.h"
// Notice::popup_type is a plain uint8_t whose 0 means "unspecified" -- and today PopupType::NONE
// happens to be 0 while GENERAL is 1, so a raw cast would turn every default notice into NONE.
// Map 0 to GENERAL at this boundary.
static PopupType popup_type_of(const deluge::base::notify::Notice& n) {
	return n.popup_type ? static_cast<PopupType>(n.popup_type) : PopupType::GENERAL;
}

void apply_drained_facts(const deluge::base::notify::DirtySet& d) {
	using namespace deluge::base::notify;
	// A kit's MIDI input posts the row it selected; the selection, and the knobs and grid showing it, change before
	// the redraws read them.
	if (d.has(Dirty::SelectedDrum)) {
		deluge::gui::shell_host::apply_midi_drum_selections();
	}
	// A clip's row colours changed (an undo, a scale change, a row's colour): where a root draws an instrument clip's
	// rows, legacy's colour cache is filled again before anything redraws them, and the device hook fires once.
	if (d.has(Dirty::RowColours)) {
		const RootUI* drawing = getRootUI();
		const Clip* clip = getCurrentClip();
		if (clip != nullptr && clip->type == ClipType::INSTRUMENT
		    && (drawing == &instrumentClipView || instrumentClipIs(drawing) || automation_is(drawing))) {
			deluge::gui::ui::refresh_legacy_row_colours();
		}
	}
	// The clip view peeks fill notes while fill is held.
	if (d.has(Dirty::FillMode) && instrumentClipIs(getRootUI())) {
		uiNeedsRendering(getRootUI(), 0xFFFFFFFF, 0);
	}
}

void drain_notifications() {
	using namespace deluge::base::notify;
	// A clear the song menu asked for, outside any tick, before anything below reads the song it replaces.
	deluge::gui::shell_host::runPendingSongActions();
	const DirtySet d = dirty().drain(DirtyConsumer::Legacy);
	apply_drained_facts(d);
	// The shell keeps its own copy of every fact; a guest asleep when one arrives is woken for it.
	shellHostUI.wakeForPendingFacts();
	// So is a root view whose body is a scene, while it is the current UI: an undo or a sample load redraws it.
	if (const ::UI* root = deluge::gui::ui::shellRuntime().rootHost();
	    root != nullptr && getCurrentUI() == root && dirty().pending(DirtyConsumer::Shell)) {
		deluge::gui::ui::ShellRuntime::armTickSoon();
	}
	if (d.any()) {
		// The stem export ended: its DONE window, in place of the cancel window if that is up.
		if (d.has(Dirty::StemExportFinished)) {
			(void)deluge::gui::ui::openSongMenu(deluge::gui::ui::SongMenu::DoneStemExport);
		}
		const LegacyRedraw r = legacy_redraw_for(d);
		RootUI* root = getRootUI();

		// Re-dispatches the legacy `RootUI::notifyPlaybackBegun()`/`playbackEnded()` hooks, before any
		// redraw below runs: those overrides mutate state beyond redrawing (the arranger's ends a held
		// track's audition and its follow; the clip views re-run reassessAllAuditionStatus()), so
		// raise(Dirty::PlaybackState) alone can't reproduce them.
		if (d.has(Dirty::PlaybackState)) {
			// Every playback start/stop raises PlaybackState unconditionally (playback_handler.cpp
			// setupPlayback()/endPlayback()), so this edge detector always sees the transition; the
			// on-screen guard is applied only here, on the re-dispatch below.
			static bool was_playing = false;
			const bool playing = playbackHandler.playbackState != 0;
			if (playing != was_playing) {
				if (playing) {
					// Only re-dispatch when the root UI is on screen, with the exception of the
					// note / note-row editor, so note edits stay audible.
					const bool in_note_editor =
					    deluge::gui::ui::noteEditorOpen() || deluge::gui::ui::noteRowEditorOpen();
					if (root && (getCurrentUI() == root || in_note_editor)) {
						root->notifyPlaybackBegun();
					}
				}
				else if (currentSong && root) { // same on-screen guard as playback start
					root->playbackEnded();
				}
				was_playing = playing;
			}
		}
		// The held track's row may now play another clip: the knobs follow it. Dirty::OutputChanged carries no
		// output identity, so the held row's own track is read again.
		if (d.has(Dirty::OutputChanged) && arrangerIs(root)) {
			arrangerRefreshHeldRowModTarget();
		}

		if (root && (r.main_rows || r.sidebar_rows)) {
			uiNeedsRendering(root, r.main_rows ? 0xFFFFFFFF : 0, r.sidebar_rows ? 0xFFFFFFFF : 0);
		}
		if (r.oled) {
			renderUIsForOled();
		}
		// Clears the tick squares once playbackState confirms playback has actually stopped; main's
		// `PlaybackHandler::endPlayback` (`origin/main:src/deluge/playback/playback_handler.cpp`) clears them inline.
		if (d.has(Dirty::PlaybackState) && !playbackHandler.playbackState) {
			PadLEDs::clearTickSquares();
		}
	}

	// The count-in popup. The tick tree only moves currentVisualCountForCountIn and raises
	// PlaybackState; the digit is formatted and shown here, in task context.
	static int32_t shown_count_in = 0;
	const int32_t count_in = playbackHandler.count_in_visual();
	if (count_in != shown_count_in) {
		if (count_in > 0) {
			char buffer[12];
			intToString(count_in, buffer);
			display->displayPopup(buffer, 0, true, 255, 2);
		}
		else {
			display->cancelPopup();
			// Only clear the count-in mode -- it's the only mode meaningfully set during a count-in.
			// Must be the masked compare: UI_MODE_RECORD_COUNT_IN is exclusive (45) while
			// UI_MODE_AUDITIONING is the (1 << 30) flag ORed on top, so during an audition-pad or
			// keyboard take currentUIMode is 0x4000002D and an exact compare would leave the
			// count-in mode set.
			if (isUIModeActive(UI_MODE_RECORD_COUNT_IN)) {
				currentUIMode &= UI_MODE_AUDITIONING;
			}
		}
		shown_count_in = count_in;
	}

	// Voice culling asked for the Play LED alert; skip if a blink is already running (same guard
	// the audio path applies itself). exchange(false, relaxed), not a load then a store: the
	// audio render path can set the flag again between the two, and a plain store here would
	// silently drop that re-raise.
	if (AudioEngine::cull_alert_pending.exchange(false, std::memory_order_relaxed)) {
		if (indicator_leds::getLedBlinkerIndex(IndicatorLED::PLAY) == 255) {
			indicator_leds::indicateAlertOnLed(IndicatorLED::PLAY);
		}
	}

	showQueuedNotices();
}

void showQueuedNotices() {
	using namespace deluge::base::notify;
	// One consumer: while the guest is the current UI its shell shows notices (`Shell::set_owns_notices`), so they are
	// left on the queue for it.
	if (getCurrentUI() == &shellHostUI) {
		return;
	}
	Notice n;
	while (notices().pop(n)) {
		switch (n.kind) {
		case Notice::Kind::Error:
			display->displayError(error_of(n));
			break;
		case Notice::Kind::Text: {
			// `numFlashes` is the one non-7SEG parameter of displayPopup(): OLED::displayPopup() passes
			// `!numFlashes` as `persistent`, so 0 means "stays until something removes it" (the count-in
			// popup above uses exactly that). Severity::Warn is how a notice asks for it; everything
			// else keeps the default of 3.
			const int8_t flashes = (n.severity == Notice::Severity::Warn) ? 0 : 3;
			if (n.string_id) {
				display->displayPopup(deluge::l10n::get(string_of(n)), flashes, false, 255, 1, popup_type_of(n));
			}
			else {
				display->displayPopup(n.text, flashes, false, 255, 1, popup_type_of(n));
			}
			break;
		}
		case Notice::Kind::Console:
			display->consoleText(n.string_id ? deluge::l10n::get(string_of(n)) : n.text);
			break;
		case Notice::Kind::Working:
			display->displayLoadingAnimationText(n.text);
			break;
		case Notice::Kind::ClearWorking:
			removeNoticeWorking();
			break;
		case Notice::Kind::CancelPopup:
			cancelNoticePopup();
			break;
		case Notice::Kind::Notification:
			showNoticeNotification(n.notification_title(), n.notification_value());
			break;
		case Notice::Kind::CancelNotification:
			cancelNoticeNotification();
			break;
		}
	}
}

void showNoticeNotification(const char* title, const char* value) {
	// `HorizontalMenu::displayNotification`'s own call (`origin/main:src/deluge/gui/menu_item/horizontal_menu.cpp`).
	display->displayNotification(title, value);
}

void cancelNoticePopup() {
	display->cancelPopup();
}

void removeNoticeWorking() {
	// Display::removeLoadingAnimation() is removeWorkingAnimation() on the only implementation there is (oled.h), so
	// one call clears both spellings.
	display->removeWorkingAnimation();
}

void cancelNoticeNotification() {
	// `HorizontalMenu::switchVisiblePage`/`endSession`'s own guarded cancel
	// (`origin/main:src/deluge/gui/menu_item/horizontal_menu.cpp`).
	if (display->hasPopupOfType(PopupType::NOTIFICATION)) {
		display->cancelPopup();
	}
}
