#include "ui/scenes/services/track_ops.h"
#include "project/clip_address.h"
#include "project/topology/ids.h"
#include "project/track_kind.h"
#include "ui/scenes/bind/ports/session_edits.h"
#include "ui/scenes/bind/ports/track_edits.h"
#include "ui/scenes/services/track_notices.h"

import std.compat;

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
	show_track_refusal(tracks->change_type(held, kind), TrackRefusalFrom::ChangeType);
}

bool TrackOps::select_turn(project::ClipAddress held, int8_t offset) {
	bind::TrackEdits* const tracks = edits();
	if (tracks == nullptr) {
		return false;
	}
	show_track_refusal(tracks->navigate_preset(held, offset), TrackRefusalFrom::ChangeType);
	return true;
}

std::optional<bind::EditRefusal> TrackOps::type_button(project::TrackId track, project::TrackKind kind,
                                                       bool load_held) {
	bind::TrackEdits* const tracks = edits();
	if (tracks == nullptr) {
		return std::nullopt;
	}
	// LOAD only browses presets for the types that have them; a MIDI or CV button with LOAD held changes the type.
	if (load_held && (kind == project::TrackKind::SYNTH || kind == project::TrackKind::KIT)) {
		show_track_refusal(tracks->open_track_preset_browser(track, kind), TrackRefusalFrom::ChangeType);
		return std::nullopt;
	}
	const std::expected<void, bind::EditRefusal> changed = tracks->change_track_type(track, kind);
	if (changed || changed.error() == bind::EditRefusal::Pending) {
		return std::nullopt;
	}
	// An audio kind is refused before anything about the track, and silently: no type button asks for it.
	show_track_refusal(changed.error(), kind == project::TrackKind::AUDIO ? TrackRefusalFrom::BecomeAudio
	                                                                      : TrackRefusalFrom::ChangeType);
	return changed.error();
}

bool TrackOps::select_turn(project::TrackId track, int8_t offset) {
	bind::TrackEdits* const tracks = edits();
	if (tracks == nullptr) {
		return false;
	}
	tracks->step_track_preset(track, offset);
	return true;
}

void TrackOps::colour_turn(uint32_t output_id, int8_t offset, bool fine) {
	if (bind::TrackEdits* const tracks = edits()) {
		tracks->shift_track_colour(output_id, offset, fine);
	}
}

} // namespace deluge::ui::scenes::services
