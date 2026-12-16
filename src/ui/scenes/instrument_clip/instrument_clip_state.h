#pragma once
/// @file
/// @brief The instrument clip scene's own state: what no other part of the UI holds. The presses, auditions, selected
///        row, its blink and the remembered targets are the note-edit session's; scroll, zoom and follow are the
///        scene's `timeline::TimelineState`.

#include "project/note_address.h"
#include "project/topology/ids.h"
#include "ui/scenes/bind/ports/clip_rows.h"
#include "ui/scenes/bind/ports/keyboard_facts.h"
#include "ui/scenes/services/note_edit_session.h"
#include "ui/widgets/grid/row_collapse.h"

#include <array>
#include <cstdint>
#include <optional>

namespace deluge::ui::scenes::instrument_clip {

/// @brief The drum creator, open from an audition press on a kit's pad row with no drum until its release.
struct NewKitRow {
	int16_t y = 0;                         ///< the pad row the new row lands on: at most one past either end
	std::optional<project::KitRowId> drum; ///< the drum the select encoder chose; none for none
	bool quiet = false;                    ///< SHIFT was held at the press: the browser previews nothing
};

/// @brief What the instrument clip scene holds of its own between events.
/// @brief A row a scale-mode change moved, as its collapse draws it.
struct MovedRow {
	project::NoteRowAddress row{};
	bind::PadColour colour{};
	bind::PadColour tail{};
	bind::PadColour blur{};
	bool muted = false;
	bool tails = true;
};

struct InstrumentClipState {
	/// SESSION is held, pressed with nothing else held: a mute pad's release runs its row's song macro.
	bool session_held = false;
	/// When SESSION was pressed: the macro colours show once it has been held past the short press.
	uint32_t session_pressed_ms = 0;
	/// X holds the timeline's X mode (pressed without LEARN), which its release ends, taking any popup down.
	bool x_mode = false;
	/// The hold has nudged: no new press joins it.
	bool nudged_since_first_press = false;
	/// A single press's nudge popup counts from the next square: its note was past half its square at the hold's
	/// first nudge.
	bool offsetting_nudge_display = false;
	/// ticks: each press slot's square's width within its row's loop, which a short release deletes.
	std::array<uint32_t, services::kMaxEditPresses> press_widths{};
	/// The selected kit row's mute pad is held with its audition alone: a vertical turn drags the row.
	bool dragging_kit_row = false;
	/// The drum creator is open.
	std::optional<NewKitRow> new_kit_row;
	/// ms: when SCALE was pressed with no other arm taking it, which a short release toggles scale mode from.
	std::optional<uint32_t> scale_pressed_ms;
	/// ms: when SCALE was refused on a kit, KIT's LED blinking from then.
	std::optional<uint32_t> kit_alert_from_ms;
	/// The rows a scale-mode change moved, sliding to their new pad rows; edit and sidebar pads wait it out.
	widgets::grid::RowCollapse collapse;
	/// What each of `collapse`'s rows draws, read when its first step is drawn.
	std::array<MovedRow, widgets::grid::kRowCollapseRows> moved_rows{};
	/// `collapse`'s rows have been drawn into it.
	bool moved_rows_drawn = false;
};

} // namespace deluge::ui::scenes::instrument_clip
