#include "ui/scenes/services/note_turns.h"

#include "base/notify/notice_queue.h"
#include "gui/l10n/strings.h"
#include "project/iterance.h"
#include "project/note_params.h"
#include "ui/scenes/bind/ports/error_code.h"
#include "ui/scenes/bind/ports/note_edits.h"
#include "ui/scenes/menu/chains.h"
#include "ui/scenes/menu/menu_scene.h"
#include "ui/scenes/menu/node.h"
#include "ui/scenes/menu/nodes/note.h"
#include "ui/scenes/registry.h"
#include "ui/scenes/services/note_edit_session.h"
#include "ui/scenes/services/note_readout.h"

import std.compat;

import deluge.base.text.number_format;

namespace deluge::ui::scenes::services {

namespace {

/// @return Whether the menu's note editor or note-row editor lies over the root.
bool menu_note_editor(const NoteEditSession& session) {
	const std::optional<NoteSurface> owner = session.owner();
	return owner == NoteSurface::MENU_NOTE || owner == NoteSurface::MENU_NOTE_ROW;
}

/// @return Whether the menu's note-row editor lies over the root.
bool menu_row_editor(const NoteEditSession& session) {
	return session.owner() == NoteSurface::MENU_NOTE_ROW;
}

/// @return Whether the automation view owns note edits: its velocity editor draws the velocity as it changes.
bool automation_view(const NoteEditSession& session) {
	const std::optional<NoteSurface> owner = session.owner();
	return owner == NoteSurface::AUTOMATION_NOTES || owner == NoteSurface::AUTOMATION_PARAMS;
}

/// @return Whether the menu is up showing the held notes' velocity: its velocity item, or the note editor's root drawn
///         horizontally, which shows the velocity among the others. A held-note turn over the clip reaches it too.
bool menu_shows_note_velocity() {
	const menu::MenuScene& menu = menu_scene();
	if (!menu.on_stack()) {
		return false;
	}
	const menu::Node* const focused = menu.focused();
	return focused == &menu::nodes::note_velocity
	       || (focused == &menu::nodes::note_editor_root
	           && menu::renders_horizontal(menu::nodes::note_editor_root, menu.menu_context()));
}

/// @brief Show a note or row param's value on @p readout.
void show_value(NoteReadout& readout, project::NoteParam param, const bind::TurnValue& value) {
	switch (param) {
	case project::NoteParam::PROBABILITY:
		readout.show_probability(value.value, value.latched);
		break;
	case project::NoteParam::ITERANCE:
		readout.show_iterance(project::Iterance::from_packed(value.value));
		break;
	case project::NoteParam::FILL:
		readout.show_fill(value.value);
		break;
	case project::NoteParam::VELOCITY:
		break;
	}
}

/// @return The note param that shows as @p param does.
project::NoteParam shown_as(project::RowParam param) {
	switch (param) {
	case project::RowParam::PROBABILITY:
		return project::NoteParam::PROBABILITY;
	case project::RowParam::ITERANCE:
		return project::NoteParam::ITERANCE;
	case project::RowParam::FILL:
		break;
	}
	return project::NoteParam::FILL;
}

/// @return The write a turn makes: a change once its value shows, else a read that shows it.
bind::TurnWrite write_of(bool changes) {
	return changes ? bind::TurnWrite::Change : bind::TurnWrite::Read;
}

void turn_velocity(bind::NoteEdits& edits, NoteEditSession& session, std::span<const project::NoteSpan> notes,
                   int32_t offset) {
	// the automation view and the menu's editors show the velocity as it changes, so their first detent changes it
	const bool automation = automation_view(session);
	const bool changes = session.readout().up() || automation || menu_note_editor(session);
	const bind::SeenVelocity seen = edits.turn_velocity(notes, offset, write_of(changes));
	if (menu_shows_note_velocity()) {
		menu_scene().read_value_again();
		return;
	}
	show_velocity(session.readout(), seen, offset, automation);
}

} // namespace

void show_velocity(NoteReadout& readout, const bind::SeenVelocity& seen, int32_t offset, bool value_shown_elsewhere) {
	if (!seen.has_value()) {
		return;
	}
	const auto* velocity = std::get_if<uint8_t>(&*seen);
	if (velocity == nullptr) {
		// several notes of other velocities: no one value to show, only which way they went
		const l10n::String went =
		    offset >= 0 ? l10n::String::STRING_FOR_VELOCITY_INCREASED : l10n::String::STRING_FOR_VELOCITY_DECREASED;
		readout.show(static_cast<uint16_t>(std::to_underlying(went)), ReadoutKind::General);
		return;
	}
	if (!value_shown_elsewhere) {
		readout.show("Velocity: " + deluge::base::text::int_text(*velocity), ReadoutKind::General);
	}
}

void turn_notes(bind::NoteEdits& edits, NoteEditSession& session, std::span<const project::NoteSpan> notes,
                project::NoteParamChange change) {
	if (change.param == project::NoteParam::VELOCITY) {
		turn_velocity(edits, session, notes, change.offset);
		return;
	}
	// the menu's editors show the value themselves, and stop a fill at its last mode
	const bool in_editor = menu_note_editor(session);
	change.wraps = !in_editor;
	const bool changes = in_editor || session.readout().param_showing();
	const std::optional<bind::TurnValue> value = edits.change_notes(notes, change, write_of(changes));
	if (!in_editor && value.has_value()) {
		show_value(session.readout(), change.param, *value);
	}
}

void turn_row(bind::NoteEdits& edits, NoteEditSession& session, project::RowAddress row,
              project::RowParamChange change) {
	// the menu's row editor shows the value itself, and stops a fill at its last mode
	const bool in_editor = menu_row_editor(session);
	change.wraps = !in_editor;
	const bool changes = in_editor || session.readout().param_showing();
	const std::expected<std::optional<bind::TurnValue>, bind::ErrorCode> value =
	    edits.change_row(row, change, write_of(changes));
	if (!value.has_value()) {
		base::notify::notice_error_code(value.error().code);
		return;
	}
	if (!in_editor && value->has_value()) {
		show_value(session.readout(), shown_as(change.param), **value);
	}
}

} // namespace deluge::ui::scenes::services
