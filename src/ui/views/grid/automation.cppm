module;
/// @file
/// @brief The automation view's pads: the overview, the param editor, the note editor or its velocity fold over the
///        main pads, and the context's sidebar.
///
/// Ports main's `performActualRender` and `renderSidebar`
/// (`origin/main:src/deluge/gui/views/automation_view.cpp`) with the column renders of its editor layouts
/// (`renderAutomationEditor`, `renderNoteEditor`) and `renderUndefinedArea`. The playhead is not drawn here:
/// `views::grid::playhead` goes over this frame.

export module deluge.ui.views.grid.automation;
import std.compat;
import deluge.ui.gfx.color;
import deluge.ui.gfx.palette;
import deluge.ui.widgets.grid.columns;
import deluge.ui.widgets.grid.frame;
import deluge.ui.widgets.grid.param_shortcut_overview;
export import deluge.ui.views.grid.clip_sidebar;
export import deluge.ui.views.grid.track_sidebar;

export namespace deluge::ui::views::grid {

/// @brief The main pads' columns and rows.
inline constexpr size_t kAutomationColumns = 16;
inline constexpr size_t kAutomationRows = 8;

/// @brief The columns past the end of what the editor shows (the clip's, row's or arrangement's length) or, in the
///        triplets view, a square that is not defined: each painted `colors::grey` on every row, over the column's
///        own pads, as `renderUndefinedArea` paints them.
struct UndefinedArea {
	std::bitset<kAutomationColumns> columns; ///< bit x: column x is undefined
};

/// @brief What the automation view's pads show.
struct AutomationGrid {
	/// @brief The overview: a mark per shortcut pad. A kit with no row selected and affect-entire off, and a MIDI or
	///        gate drum's row, show every pad absent.
	struct Overview {
		widgets::grid::ShortcutOverview pads;
	};
	/// @brief The param editor: each column's value bar, none for a column with no lane to read (black).
	struct Editor {
		std::array<std::optional<widgets::grid::AutomationData>, kAutomationColumns> columns{};
		UndefinedArea undefined;
	};
	/// @brief The note editor: each column's velocity bar, none for a column with no note row to read (black).
	///        `VelocityData::velocity` is the square's highest velocity.
	struct Notes {
		std::array<std::optional<widgets::grid::VelocityData>, kAutomationColumns> columns{};
		UndefinedArea undefined;
	};
	/// @brief The folded note editor: each pad's colour, resolved over every note row, indexed `[x][y]`, row 0 at the
	///        bottom.
	struct Fold {
		std::array<std::array<gfx::Color, kAutomationRows>, kAutomationColumns> pads{};
		UndefinedArea undefined;
	};

	std::variant<Overview, Editor, Notes, Fold> body;
	/// @brief The context's sidebar: a clip's (both columns black, with the session macros while SESSION is held, as
	///        the audio clip view draws it) or the arrangement's tracks'. An instrument clip's mute and audition
	///        columns arrive with `ClipSidebar`'s per-row extension.
	std::variant<ClipSidebar, TrackSidebar> sidebar;
};

/// @brief Paint the main pads from `d.body` and the sidebar from `d.sidebar`.
///
/// | body | main pads |
/// |---|---|
/// | `Overview` | `param_shortcut_overview` |
/// | `Editor` | `automation_column` per column, black for none; then the undefined area |
/// | `Notes` | `velocity_column` per column, black for none; then the undefined area |
/// | `Fold` | each pad as given; then the undefined area |
///
/// The sidebar is `clip_sidebar(f, 16, …)` or `track_sidebar(f, …)`.
/// @param f The root frame: 16 main columns and the two sidebar columns.
/// @param d What to show.
void automation(widgets::grid::GridFrame& f, const AutomationGrid& d);
/// @brief `automation`'s main pads alone, drawn into @p main, a frame whose corner is the main pads'.
void automation_main(widgets::grid::GridFrame& main, const AutomationGrid& d);
/// @brief `automation`'s sidebar alone.
/// @param f The root frame.
void automation_sidebar(widgets::grid::GridFrame& f, const AutomationGrid& d);

} // namespace deluge::ui::views::grid
