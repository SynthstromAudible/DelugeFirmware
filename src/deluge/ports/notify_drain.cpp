#include "ports/notify_drain.h"
#include "ports/view.h"

#include "app/guest.h"
#include "app/ui_host.h"
#include "base/notify/dirty_set.h"
#include "base/notify/notice_queue.h"
#include "base/notify/outcome.h"
#include "definitions_cxx.hpp"
#include "io/midi/midi_follow.h"
#include "model/clip/row_colours.h"
#include "model/song/song.h"
#include "playback/playback_handler.h"
#include "ports/arranger_root.h"
#include "ports/automation_view.h"
#include "ports/drum_selection.h"
#include "ports/knob_focus.h"
#include "ports/legacy_ui_modes.h"
#include "ports/shell_guest_knobs.h"
#include "ports/song_actions.h"
#include "ports/song_menus.h"
#include "processing/engines/audio_engine.h"
import std.compat;
void apply_drained_facts(const deluge::base::notify::DirtySet& d) {
	using namespace deluge::base::notify;
	// A kit's MIDI input posts the row it selected; the selection, and the knobs and grid showing it, change before
	// the redraws read them.
	if (d.has(Dirty::SelectedDrum)) {
		deluge::ports::apply_midi_drum_selections();
	}
	// A clip's row colours changed (an undo, a scale change, new rows, a row's colour): where a root draws an
	// instrument clip's rows, the device hook that follows them fires once.
	if (d.has(Dirty::RowColours)) {
		const Clip* clip = getCurrentClip();
		if (clip != nullptr && clip->type == ClipType::INSTRUMENT
		    && (deluge::ports::view::root_is(deluge::ui::scenes::root_kind::kInstrumentClip)
		        || deluge::ports::view::root_is(deluge::ui::scenes::root_kind::kAutomation))) {
			deluge::model::row_colours_changed(deluge::gui::ui::device_colours_follow_clip());
		}
	}
	// A clip became its output's active one as the song played: MIDI follow's controller takes its values.
	if (d.has(Dirty::FollowFeedback)) {
		deluge::midi::follow::send_feedback();
	}
	// The clip view peeks fill notes while fill is held.
	if (d.has(Dirty::FillMode) && deluge::ports::view::root_is(deluge::ui::scenes::root_kind::kInstrumentClip)) {
		deluge::ports::view::redraw_grid(true, false);
	}
}

void drain_notifications() {
	using namespace deluge::base::notify;
	// A clear the song menu asked for, outside any tick, before anything below reads the song it replaces.
	deluge::ports::runPendingSongActions();
	// Stem export's DONE window, which the global controls asked for on the tick that saw the export end; in place of
	// the cancel window if that is up.
	if (deluge::gui::ui::takeDoneStemExport()) {
		(void)deluge::gui::ui::openSongMenu(deluge::gui::ui::SongMenu::DoneStemExport);
	}
	const DirtySet d = dirty().drain(DirtyConsumer::Ports);
	apply_drained_facts(d);
	// The pads are the shell's, which takes the facts that redraw them from its own copy: asking it here would raise
	// them again for this drain, every pass.
	if (d.any() && ports_redraw_for(d).oled) {
		deluge::ports::view::redraw_screen();
	}

	// Voice culling asked for PLAY's alert; the global controls start it on their next tick. exchange(false), not a
	// load then a store: the audio path can set the flag again between the two.
	if (AudioEngine::cull_alert_pending.exchange(false, std::memory_order_relaxed)) {
		deluge::gui::ui::requestPlayAlert();
		deluge::app::arm_tick_soon();
	}

	// With no UI current (a song swap) nothing ticks the shell, and no scene may read the song; its notices still show,
	// as legacy's display kept compositing its popups.
	if (deluge::ports::view::between_songs()) {
		deluge::app::ui_host().show_notices_with_no_ui();
	}
	// The shell keeps its own copy of every fact and shows every notice; a guest asleep when one arrives is woken for
	// it, after this pass's own raises above.
	deluge::app::guest().wake_for_pending_facts();
	// So is a root view whose body is a scene, while it is the current UI: an undo or a sample load redraws it, a knob
	// turn's popup shows.
	if (deluge::app::ui_host().root_host() && !deluge::app::guest().is_open()
	    && (dirty().pending(DirtyConsumer::Shell) || notices().size() != 0
	        || deluge::base::notify::outcomes().size() != 0)) {
		deluge::app::arm_tick_soon();
	}
}
