/// @file
/// @brief Selecting a kit's drum, and applying the rows a kit's MIDI input posted.

#include "gui/ui/shell_host/drum_selection.h"
#include "base/notify/dirty_set.h"
#include "definitions_cxx.hpp"
#include "gui/ui/legacy_ui_modes.h"
#include "gui/ui/shell_host/knob_focus.h"
#include "ui/scenes/services/note_code_notice.h"

#include "definitions_cxx.hpp"
#include "gui/ui/note_edit_seam.h"
#include "gui/ui/shell_guest_note_session.h"
#include "gui/ui/shell_host/root_views.h"
#include "gui/ui/shell_note_mode.h"
#include "gui/views/automation_root.h"
#include "gui/views/instrument_clip_root.h"
#include "model/clip/instrument_clip.h"
#include "model/drum/drum.h"
#include "model/instrument/kit.h"
#include "model/song/song.h"
#include "ui/scenes/bind/ports/audition_voices.h"
#include "util/sound_menu_open.h"
import std;

namespace deluge::gui::shell_host {

namespace {

namespace note_edit = deluge::gui::ui::note_edit;

/// @brief Refreshes what shows the selection on @p clip, the kit's clip on screen, with its view current.
void refresh_selection(Clip& clip, bool changed, bool send_midi_feedback) {
	const bool automation = automation_current();
	const bool affect_entire = static_cast<InstrumentClip&>(clip).affectEntire;
	// With AFFECT ENTIRE on, the knobs control the whole kit, whichever row is selected.
	if (!affect_entire && changed) {
		deluge::gui::shell_host::focus_knobs_on(&clip, send_midi_feedback);
	}
	// The automation overview lists the selected drum's params.
	if (automation && !affect_entire && changed && note_edit::root_surface() != note_edit::Surface::AUTOMATION_NOTES) {
		automation_params_drum_changed();
	}
	deluge::base::notify::raise(deluge::base::notify::Dirty::GridMain);
	deluge::base::notify::raise(deluge::base::notify::Dirty::GridSidebar);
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
	if (deluge::gui::ui::clip_screen_current() || in_note_editor) {
		refresh_selection(*clip, changed, send_midi_feedback);
		return;
	}
	// Another view is on top: the knobs' owner stays, the grid is redrawn.
	deluge::base::notify::raise(deluge::base::notify::Dirty::GridMain);
	deluge::base::notify::raise(deluge::base::notify::Dirty::GridSidebar);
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

void show_drum_name(Drum* drum) {
	deluge::ui::scenes::services::show_drum(deluge::gui::ui::shared_note_edit_session(),
	                                        drum != nullptr ? drum_shown(*drum)
	                                                        : deluge::ui::scenes::bind::DrumShown{.name = "NONE"});
}

deluge::ui::scenes::bind::DrumShown drum_shown(Drum& drum) {
	return {.name = drum.getDrumName(), .type = drum.type};
}

} // namespace deluge::gui::shell_host
