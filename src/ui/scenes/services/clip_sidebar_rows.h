#pragma once
/// @file
/// @brief An instrument clip's sidebar as a clip view draws it (`InstrumentClipView::renderSidebar`), from what the
///        clip port says of the clip and what the note-edit session holds.

#include "ui/gfx/grid/pad_grid.h"
#include "ui/gfx/grid/rgb.h"
#include "ui/scenes/bind/ports/clip_facts.h"
#include "ui/scenes/bind/ports/keyboard_facts.h"
#include "ui/scenes/services/note_edit_session.h"
#include "ui/views/grid/clip_sidebar.h"
#include "ui/widgets/grid/sidebar.h"

import std.compat;

namespace deluge::ui::scenes::services {

/// @brief The sidebar of the instrument clip @p fact describes: each row's mute and audition pads, the auditioned rows
///        pressed, and in the note editor the selected row blinking.
/// @param fact        The clip port's `clip_sidebar`.
/// @param session     The auditioned rows and the selected row.
/// @param note_editor The view shows the note editor; the note-row editor menu open over the clip counts too.
/// @param row_flash   The selected row's blink is in its on phase.
/// @param learn_flash The MIDI learn flash is in its on phase.
/// @param root_flash  SCALE held, the default root note's flash is in its on phase.
[[nodiscard]] inline views::grid::ClipSidebar clip_sidebar_of(const bind::ClipSidebarFact& fact,
                                                              const NoteEditSession& session, bool note_editor,
                                                              bool row_flash, bool learn_flash, bool root_flash) {
	namespace grid = widgets::grid;
	const auto rgb = [](bind::PadColour c) { return RGB{.r = c.r, .g = c.g, .b = c.b}; };
	views::grid::ClipSidebar out{.macros = false, .cells = {}, .rows = std::nullopt};
	out.status.active = rgb(fact.active);
	out.status.stopped = rgb(fact.muted);
	const bool in_note_editor = note_editor || fact.note_row_editor;
	// The blink is on the last auditioned row, which `main` reads, and the bottom row before any audition.
	const uint8_t selected_y = session.selected_row().transform([](const SelectedRow& r) { return r.y; }).value_or(0);
	const auto auditioned = session.auditioned_rows();
	std::array<views::grid::ClipSidebarRow, gfx::grid::kDelugeGrid.rows> rows{};
	for (size_t y = 0; y < rows.size(); ++y) {
		const bind::ClipSidebarRowFact& row = fact.rows[y];
		views::grid::ClipSidebarRow& s = rows[y];
		// A kit's pad row with no drum shows no mute pad.
		if (!fact.kit || row.has_row) {
			s.mute = grid::StatusPad{.active = !row.muted,
			                         .midi_flash_on = learn_flash,
			                         .has_midi_command = row.mute_learned,
			                         .midi_learn_selected = row.mute_learn_held};
		}
		s.audition = grid::AuditionPad{.row_colour = rgb(row.colour),
		                               .pressed = y < auditioned.size() && auditioned[y],
		                               .midi_flash_on = learn_flash,
		                               .midi_assigned = row.input_learned,
		                               .holding_for_learn = row.input_learn_held,
		                               // The learn flash's arm comes before the blink, as `main`'s audition square
		                               // draws: the pad carries the blink rather than the view painting over it.
		                               .note_row_flash = in_note_editor && y == selected_y && row_flash,
		                               .selected_drum = row.selected_drum,
		                               .in_note_editor = in_note_editor,
		                               .kit = fact.kit,
		                               .affect_entire_hidden = fact.affect_entire_hides_drum,
		                               .scale_mode_button = fact.scale_mode_button,
		                               .default_root_flash = row.default_root && root_flash,
		                               .root_note = row.root_note,
		                               .selecting_ranges = fact.selecting_ranges,
		                               .within_range = row.within_range};
	}
	out.rows = rows;
	return out;
}

} // namespace deluge::ui::scenes::services
