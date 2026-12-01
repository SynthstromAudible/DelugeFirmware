#include "ui/scenes/services/track_ops.h"

namespace deluge::ui::scenes::services {

void TrackOps::type_button(project::ClipAddress held, project::TrackKind kind, bool load_held) {
	bind::TrackEdits* const tracks = edits();
	if (tracks == nullptr) {
		return;
	}
	// LOAD only browses presets for the types that have them; a MIDI or CV button with LOAD held changes the type.
	if (load_held && (kind == project::TrackKind::SYNTH || kind == project::TrackKind::KIT)) {
		tracks->open_preset_browser(held, kind);
		return;
	}
	(void)tracks->change_type(held, kind);
}

bool TrackOps::select_turn(project::ClipAddress held, int8_t offset) {
	bind::TrackEdits* const tracks = edits();
	if (tracks == nullptr) {
		return false;
	}
	tracks->navigate_preset(held, offset);
	return true;
}

void TrackOps::colour_turn(uint32_t output_id, int8_t offset, bool fine) {
	if (bind::TrackEdits* const tracks = edits()) {
		tracks->shift_track_colour(output_id, offset, fine);
	}
}

} // namespace deluge::ui::scenes::services
