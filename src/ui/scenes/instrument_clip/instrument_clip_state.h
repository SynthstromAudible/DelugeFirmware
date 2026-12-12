#pragma once
/// @file
/// @brief The instrument clip scene's own state: what no other part of the UI holds. The presses, auditions, selected
///        row, its blink and the remembered targets are the note-edit session's; scroll, zoom and follow are the
///        scene's `timeline::TimelineState`.

#include "project/topology/ids.h"
#include "ui/scenes/services/note_edit_session.h"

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
struct InstrumentClipState {
	/// SESSION is held: the sidebar shows the session macros.
	bool session_held = false;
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
};

} // namespace deluge::ui::scenes::instrument_clip
