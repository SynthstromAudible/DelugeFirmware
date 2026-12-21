#include "gui/ui/notify_drain.h"

#include "base/notify/dirty_set.h"
#include "base/notify/notice_queue.h"
#include "base/notify/outcome.h"
#include "definitions_cxx.hpp"
#include "gui/ui/root_ui.h"
#include "gui/ui/shell_guest_knobs.h"
#include "gui/ui/shell_host/drum_selection.h"
#include "gui/ui/shell_host/knob_focus.h"
#include "gui/ui/shell_host/song_actions_port.h"
#include "gui/ui/shell_host_ui.h"
#include "gui/ui/shell_runtime.h"
#include "gui/ui/song_menus.h"
#include "gui/ui/ui.h"
#include "gui/views/arranger_root.h"
#include "gui/views/automation_root.h"
#include "gui/views/instrument_clip_root.h"
#include "gui/views/keyboard_root.h"
#include "hid/led/pad_leds.h"
#include "model/clip/row_colours.h"
#include "model/song/song.h"
#include "playback/playback_handler.h"
#include "processing/engines/audio_engine.h"
import std.compat;
void apply_drained_facts(const deluge::base::notify::DirtySet& d) {
	using namespace deluge::base::notify;
	// A kit's MIDI input posts the row it selected; the selection, and the knobs and grid showing it, change before
	// the redraws read them.
	if (d.has(Dirty::SelectedDrum)) {
		deluge::gui::shell_host::apply_midi_drum_selections();
	}
	// A clip's row colours changed (an undo, a scale change, new rows, a row's colour): where a root draws an
	// instrument clip's rows, the device hook that follows them fires once.
	if (d.has(Dirty::RowColours)) {
		const RootUI* drawing = getRootUI();
		const Clip* clip = getCurrentClip();
		if (clip != nullptr && clip->type == ClipType::INSTRUMENT
		    && (instrumentClipIs(drawing) || automation_is(drawing))) {
			deluge::model::row_colours_changed();
		}
	}
	// The clip view peeks fill notes while fill is held.
	if (d.has(Dirty::FillMode) && instrumentClipIs(getRootUI())) {
		uiNeedsRendering(getRootUI(), 0xFFFFFFFF, 0);
	}
	// The current clip was handed to another (a kit swap's copy, or its undo's original): the clip view open on the one
	// it left opens on it, and draws it whole.
	if (d.has(Dirty::CurrentClip)) {
		RootUI* const root = getRootUI();
		const bool opened = instrumentClipIs(root)    ? instrumentClipFollowCurrentClip()
		                    : automation_is(root)     ? automation_follow_current_clip()
		                    : root == &keyboardScreen ? keyboard_follow_current_clip()
		                                              : false;
		if (opened) {
			uiNeedsRendering(root, 0xFFFFFFFF, 0xFFFFFFFF);
			raise(Dirty::Oled);
		}
	}
	// The view LEDs are set again (`ModKnobs` restarts their blink on the shell's side of the fact).
	if (d.has(Dirty::ViewLeds)) {
		deluge::gui::shell_host::resend_view_leds();
	}
}

void drain_notifications() {
	using namespace deluge::base::notify;
	// A clear the song menu asked for, outside any tick, before anything below reads the song it replaces.
	deluge::gui::shell_host::runPendingSongActions();
	// Stem export's DONE window, which the global controls asked for on the tick that saw the export end; in place of
	// the cancel window if that is up.
	if (deluge::gui::ui::takeDoneStemExport()) {
		(void)deluge::gui::ui::openSongMenu(deluge::gui::ui::SongMenu::DoneStemExport);
	}
	const DirtySet d = dirty().drain(DirtyConsumer::Legacy);
	apply_drained_facts(d);
	if (d.any()) {
		const LegacyRedraw r = legacy_redraw_for(d);
		RootUI* root = getRootUI();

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

	// A count-in's end clears its mode (the global controls show and cancel its popup). Only the count-in mode is
	// meaningfully set during a count-in. Must be the masked compare: UI_MODE_RECORD_COUNT_IN is exclusive (45) while
	// UI_MODE_AUDITIONING is the (1 << 30) flag ORed on top, so during an audition-pad or keyboard take currentUIMode
	// is 0x4000002D and an exact compare would leave the count-in mode set.
	static int32_t cleared_count_in = 0;
	const int32_t count_in = playbackHandler.count_in_visual();
	if (count_in != cleared_count_in) {
		if (count_in == 0 && isUIModeActive(UI_MODE_RECORD_COUNT_IN)) {
			currentUIMode &= UI_MODE_AUDITIONING;
		}
		cleared_count_in = count_in;
	}

	// Voice culling asked for PLAY's alert; the global controls start it on their next tick. exchange(false), not a
	// load then a store: the audio path can set the flag again between the two.
	if (AudioEngine::cull_alert_pending.exchange(false, std::memory_order_relaxed)) {
		deluge::gui::ui::requestPlayAlert();
		deluge::gui::ui::ShellRuntime::armTickSoon();
	}

	// With no UI current (a song swap) nothing ticks the shell, and no scene may read the song; its notices still show,
	// as legacy's display kept compositing its popups.
	if (uiStackEmpty()) {
		deluge::gui::ui::shellRuntime().showNoticesWithNoUI();
	}
	// The shell keeps its own copy of every fact and shows every notice; a guest asleep when one arrives is woken for
	// it, after this pass's own raises above.
	shellHostUI.wakeForPendingFacts();
	// So is a root view whose body is a scene, while it is the current UI: an undo or a sample load redraws it, a knob
	// turn's popup shows.
	if (const ::UI* root = deluge::gui::ui::shellRuntime().rootHost();
	    root != nullptr && getCurrentUI() == root
	    && (dirty().pending(DirtyConsumer::Shell) || notices().size() != 0
	        || deluge::base::notify::outcomes().size() != 0)) {
		deluge::gui::ui::ShellRuntime::armTickSoon();
	}
}
