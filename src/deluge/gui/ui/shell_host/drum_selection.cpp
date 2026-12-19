/// @file
/// @brief Selecting a kit's drum, and applying the rows a kit's MIDI input posted.

#include "gui/ui/shell_host/drum_selection.h"
#include "base/notify/notice_queue.h"
#include "definitions_cxx.hpp"
#include "gui/ui/shell_host/knob_focus.h"

#include "base/notify/notice_queue.h"
#include "definitions_cxx.hpp"
#include "gui/ui/note_edit_seam.h"
#include "gui/ui/shell_guest_note_session.h"
#include "gui/ui/shell_host/root_views.h"
#include "gui/ui/ui.h"
#include "gui/views/automation_root.h"
#include "gui/views/instrument_clip_root.h"
#include "gui/views/keyboard_root.h"
#include "hid/led/indicator_leds.h"
#include "model/clip/instrument_clip.h"
#include "model/drum/drum.h"
#include "model/instrument/kit.h"
#include "model/song/song.h"
#include "ui/scenes/bind/ports/audition_voices.h"
#include "ui/scenes/services/note_edit_session.h"
#include "ui/scenes/services/note_readout.h"
#include "util/note_editor_open.h"
#include "util/sound_menu_open.h"
import std;

namespace deluge::gui::shell_host {

namespace {

/// @brief The note readout the clip views show a held value in (`services/note_readout.h`).
[[nodiscard]] deluge::ui::scenes::services::NoteReadout& readout() {
	return deluge::gui::ui::shared_note_edit_session().readout();
}

namespace note_edit = deluge::gui::ui::note_edit;

/// @brief Refreshes what shows the selection on @p clip, the kit's clip on screen, with its view current.
void refresh_selection(Clip& clip, bool changed, bool send_midi_feedback) {
	const bool automation = automation_current();
	const bool affect_entire = static_cast<InstrumentClip&>(clip).affectEntire;
	// With AFFECT ENTIRE on, the knobs control the whole kit, whichever row is selected.
	if (!affect_entire && changed) {
		deluge::gui::shell_host::focus_knobs_on(&clip, send_midi_feedback);
	}
	if (automation && !affect_entire && changed) {
		// The automation overview lists the selected drum's params.
		if (note_edit::root_surface() != note_edit::Surface::AUTOMATION_NOTES) {
			automation_params_drum_changed();
		}
		uiNeedsRendering(getRootUI());
	}
	else if (getCurrentUI() != &keyboardScreen) {
		renderingNeededRegardlessOfUI(0, 0xFFFFFFFF);
	}
}

} // namespace

void select_drum(Drum* drum, bool redraw, Kit* kit, bool send_midi_feedback) {
	Clip* clip = getCurrentClip();
	if (kit == nullptr) {
		if (clip == nullptr) {
			return;
		}
		kit = static_cast<Kit*>(clip->output);
	}
	const bool in_note_editor = deluge::gui::ui::noteEditorOpen() || deluge::gui::ui::noteRowEditorOpen();
	bool changed = false;
	if (kit->selected_drum() != drum && (!deluge::gui::ui::menuCurrent() || in_note_editor)
	    && !deluge::gui::ui::drumSelectionFrozen()) {
		kit->select_drum(drum);
		changed = true;
	}
	// Only the clip on screen shows the selection: a note for another clip's kit refreshes nothing. The kit's
	// *active* clip is not the test, so a clip edited while another plays still clears its stale audition squares.
	if (!redraw || clip == nullptr || clip->output != kit || clip->output->type != OutputType::KIT) {
		return;
	}
	const UI* current = getCurrentUI();
	if (instrumentClipIs(current) || automation_current() || current == &keyboardScreen || in_note_editor) {
		refresh_selection(*clip, changed, send_midi_feedback);
	}
	else if (getRootUI() != &keyboardScreen) {
		// Another view is on top: the knobs' owner stays, the grid is redrawn.
		renderingNeededRegardlessOfUI(0, 0xFFFFFFFF);
	}
}

void apply_midi_drum_selections() {
	if (currentSong == nullptr) {
		return;
	}
	for (Output* output = currentSong->live.media.first_output; output != nullptr; output = output->next) {
		if (output->type != OutputType::KIT) {
			continue;
		}
		auto& kit = static_cast<Kit&>(*output);
		if (Drum* drum = kit.take_midi_selection(); drum != nullptr && kit.holds(drum)) {
			select_drum(drum, true, &kit);
		}
	}
}

namespace {

/// @brief A MIDI or gate drum blinks its LED once.
void blink_drum_led(const Drum& drum) {
	if (drum.type == DrumType::MIDI) {
		indicator_leds::blinkLed(IndicatorLED::MIDI, 1, 1);
	}
	else if (drum.type == DrumType::GATE) {
		indicator_leds::blinkLed(IndicatorLED::CV, 1, 1);
	}
}

} // namespace

void show_drum_name(Drum* drum) {
	readout().own(deluge::base::notify::notice_popup(drum != nullptr ? drum->getDrumName().c_str() : "NONE", 0, true));
	if (drum != nullptr) {
		blink_drum_led(*drum);
	}
}

deluge::ui::scenes::bind::DrumShown drum_shown(Drum& drum) {
	blink_drum_led(drum);
	return {.name = drum.getDrumName(), .type = drum.type};
}

} // namespace deluge::gui::shell_host
