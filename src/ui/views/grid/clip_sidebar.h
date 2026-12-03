#pragma once
#include "ui/gfx/grid/pad_grid.h"
#include "ui/widgets/grid/columns.h"
#include "ui/widgets/grid/frame.h"
#include "ui/widgets/grid/sidebar.h"

#include <array>
#include <cstdint>
#include <optional>

/// @file
/// @brief A clip view's sidebar: an instrument clip's mute and audition columns, or black for an audio clip, with the
///        session macros over the first column while SESSION is held.

namespace deluge::ui::views::grid {

/// @brief One pad row's two sidebar pads in an instrument clip.
struct ClipSidebarRow {
	/// The row's mute pad (`status_colour`: active is the row playing, stopped its muted colour); none draws black, as
	/// for a kit's pad row with no drum.
	std::optional<widgets::grid::StatusPad> mute{};
	/// The row's audition pad as it draws normally (`audition_colour`); its `row_colour` is also the blink's.
	widgets::grid::AuditionPad audition{};
	/// The row the note-row editor edits: `row_blink` goes over its audition pad.
	bool blink = false;
	/// The blink's phase: on paints the row colour's blur colour, off leaves the normal pad.
	bool flash_on = false;
};

/// @brief What the sidebar shows this pass.
struct ClipSidebar {
	bool macros; ///< SESSION is held: the macro column goes over the first sidebar column.
	std::array<widgets::grid::MacroCell, gfx::grid::kDelugeGrid.rows> cells; ///< Each row's macro, by row.
	/// Each row's mute and audition pads, by row with 0 at the bottom; none (an audio clip) leaves both columns black.
	std::optional<std::array<ClipSidebarRow, gfx::grid::kDelugeGrid.rows>> rows{};
	/// The mute pads' palette: `active` for a playing row, `stopped` for a muted one.
	widgets::grid::StatusColours status = widgets::grid::kDefaultStatusColours;
};

/// @brief Paint the clip's two sidebar columns.
///
/// Both columns black; then per row, with `d.rows`, the mute pad in the first column and the audition pad in the
/// second, `row_blink` over a blinking row's audition pad; then, when `d.macros`, `macros(f, main_cols, d.cells, -1)`
/// over the first column, as the legacy clip views draw the macros in place of the mute pads.
/// @param f         The root frame.
/// @param main_cols The first sidebar column.
/// @param d         What to show.
void clip_sidebar(widgets::grid::GridFrame& f, int32_t main_cols, const ClipSidebar& d);

} // namespace deluge::ui::views::grid
