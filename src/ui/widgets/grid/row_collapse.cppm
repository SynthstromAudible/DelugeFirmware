module;
/// @file
/// @brief An instrument clip's rows sliding to their new pad rows as scale mode is entered or left: legacy's
///        `UI_MODE_NOTEROWS_EXPANDING_OR_COLLAPSING`, as
/// `PadLEDs::renderNoteRowExpandOrCollapse` (`origin/main:src/deluge/hid/led/pad_leds.h`) draws it.

export module deluge.ui.widgets.grid.row_collapse;
import std.compat;
import deluge.ui.gfx.color;
export import deluge.ui.widgets.grid.frame;

export namespace deluge::ui::widgets::grid {

/// @brief How long the rows take to reach their places, in ms: legacy's `kNoteRowCollapseSpeed`.
inline constexpr uint32_t kRowCollapseMs = 150;
/// @brief How often a running collapse draws a step, in ms: `UI_MS_PER_REFRESH` (`board_config.h`).
inline constexpr uint32_t kRowCollapseStepMs = 50;
/// @brief The most rows one collapse moves: legacy's `kMaxNumAnimatedRows`, one and a half screens.
inline constexpr size_t kRowCollapseRows = 12;
/// @brief The columns a moving row carries: the main pads and the mute column.
inline constexpr size_t kRowCollapseCols = 17;

/// @brief Where one row is drawn when the collapse begins and where it ends, in pad rows (either may be off screen).
struct RowMove {
	int8_t from = 0;
	int8_t to = 0;
};

/// @brief The rows of a running collapse, and what each draws.
///
/// The owner fills `moves` and `rows` (each row as the view drew it, main pads and mute column, black where nothing
/// is) and `grey` (the main-pad columns past the clip's end, or holding no time under triplets), then starts it with
/// `begin_row_collapse`; each render hands its frame to `row_collapse` while it answers true.
struct RowCollapse {
	bool active = false;
	std::array<std::optional<RowMove>, kRowCollapseRows> moves{};
	std::array<std::array<gfx::Color, kRowCollapseCols>, kRowCollapseRows> rows{};
	std::bitset<16> grey;  ///< main-pad columns drawn grey on every row, under no moving row
	uint32_t start_ms = 0; ///< when it began
};

/// @brief How far a collapse has gone after @p elapsed_ms, Q16: 0 at its start, 65536 once it has ended (legacy's
///        `getTransitionProgress`, computed by a multiply and shift).
[[nodiscard]] int32_t row_collapse_progress(uint32_t elapsed_ms);

/// @brief Start @p s's collapse at @p now_ms; a running one restarts.
void begin_row_collapse(RowCollapse& s, uint32_t now_ms);

/// @brief Paint the running collapse's step for @p f's clock, as `renderInstrumentClipCollapseAnimation` draws a
///        note-row collapse: the mute column lit `enabled` under the rows, the grey columns, then each row drawn
///        across the one or two pad rows its position straddles, weighted by its fraction; the audition column black.
/// @param f The frame over the main pads and sidebar.
/// @param s The collapse.
/// @return True while it runs (this frame painted a step); false once it has ended, when the owner paints the view.
bool row_collapse(GridFrame& f, RowCollapse& s);

} // namespace deluge::ui::widgets::grid
