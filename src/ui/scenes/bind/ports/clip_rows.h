#pragma once
/// @file
/// @brief What an instrument clip's rows show on the main pads, read by address: each pad row's row and colours, the
///        notes that decide its columns, its squares as a press reads them, its own play position, and the clip's
///        rows drawn as a single row.

#include "base/fixed_vector.h"
#include "music/scales.h"
#include "music/western/accidental_display.h"
#include "project/clip_address.h"
#include "project/note_address.h"
#include "project/note_params.h"
#include "project/note_probability.h"
#include "ui/scenes/bind/ports/keyboard_facts.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>

namespace deluge::ui::scenes::bind {

/// The main pads' columns, and the square edges that bound them.
inline constexpr size_t kClipRowColumns = 16;

/// @brief The tick each main-pad column starts at, and the right edge after the last: what the timeline's
///        `square_edges()` answers at the scroll and zoom being drawn (a triplet square that holds no time has its two
///        edges equal).
using SquareEdges = std::array<int32_t, kClipRowColumns + 1>;

/// The most hidden pitches one in-scale row carries (the widest gap between two pitches of a preset scale, less one).
inline constexpr size_t kMaxHiddenRows = 4;

/// @brief One pad row of an instrument clip, as the main pads show it.
struct RowFact {
	/// The row on the pad row: its address when the clip has it, else (a melodic clip) the pitch it would be made at.
	project::RowAddress row{project::PitchRow{}};
	int16_t note = 0;         ///< the pitch, or a kit row's index from the bottom
	PadColour colour{};       ///< a note starting on a square, before the velocity scales it
	PadColour tail{};         ///< a note continuing through a square
	PadColour blur{};         ///< a note starting inside a square
	bool muted = false;       ///< the row is muted
	bool sounding = false;    ///< the instrument sounds the row now (its drum, or its pitch, is auditioned)
	bool tails = true;        ///< the row's notes draw their tails (the sound sustains)
	uint32_t loop_length = 0; ///< ticks: the row's own loop where it loops on its own, else the clip's
	/// The out-of-scale pitches drawn washed out on this in-scale row (a melodic clip in scale mode); none for none.
	std::optional<music::western::PitchRange> hidden;
	/// The rows of those pitches the clip has, lowest pitch first: what the washed-out notes are read from.
	base::FixedVector<project::NoteRowAddress, kMaxHiddenRows> hidden_rows;
	/// Each of `hidden_rows`' pitches, in the same order.
	base::FixedVector<int16_t, kMaxHiddenRows> hidden_pitches;
	bool operator==(const RowFact&) const = default;
};

/// @brief One note that decides some of a row's columns, in columns of the edges it was read at.
///
/// `start_col` is the column the note starts in, negative for a note that started left of the window (or a tail
/// wrapped round from the loop's end), whose start then draws nothing; `len_cols` counts the columns from `start_col`
/// through the last one its tail reaches. The cells come in the row's order: of two notes starting in one column only
/// the later is given, as that is the one the column shows.
struct RowCell {
	int16_t start_col = 0;
	uint8_t len_cols = 0;
	uint8_t velocity = 0;
	bool starts_within = false; ///< the note starts after its column's first tick
	project::FillMode fill = project::FillMode::OFF;
	bool non_default = false; ///< a probability, iterance or fill other than the default
	bool operator==(const RowCell&) const = default;
};

/// The most cells one row's window needs: one a column, the note continuing in from the left, and one wrapped tail.
inline constexpr size_t kMaxRowCells = kClipRowColumns + 2;

/// @brief The cells that decide one row's columns.
using RowCells = base::FixedVector<RowCell, kMaxRowCells>;

/// @brief One square of a row, as a press on it reads it.
struct SquareFact {
	uint8_t notes = 0;         ///< notes starting in it, or 1 for a note's tail reaching into it
	uint32_t first_pos = 0;    ///< ticks: the first such note's start
	uint32_t first_length = 0; ///< ticks: that note's length
	uint8_t velocity = 0;      ///< the notes' average velocity
	bool tail = false;         ///< the square holds only a note's tail
	bool operator==(const SquareFact&) const = default;
};

/// @brief What the clip screen shows of the clip as a whole.
struct ClipScreenFacts {
	int32_t y_scroll = 0;                    ///< the clip's row scroll
	bool scale_mode = false;                 ///< the clip is in scale mode
	uint8_t root = 0;                        ///< the song's root note, in one octave
	std::optional<music::ScaleChoice> scale; ///< the song's scale, a preset or its user scale
	uint32_t loop_length = 0;                ///< ticks: the clip's loop
	uint32_t max_zoom = 0;                   ///< ticks a square at the zoom that shows the whole clip
	bool kit = false;                        ///< the clip plays a kit
	int32_t kit_rows = 0;                    ///< a kit clip's rows
	bool affect_entire = false;              ///< a kit clip's affect-entire
	bool recording = false;                  ///< the clip records a take linearly now
	bool unarmed = false;                    ///< the clip is armed to launch or stop at no boundary
	bool playing = false;                    ///< a clock runs, the clip is active and no count-in: rows show a playhead
	int32_t live_pos = 0;                    ///< ticks: the clip's play position, where `playing`
	bool fill_mode = false;                  ///< the song's FILL is held: fill notes play, not-fill notes do not
	uint32_t max_length = 0;                 ///< ticks: the longest of the clip's loop and its rows' own loops
	/// A MIDI clip on the transpose channel under chromatic control, which scale mode leaves.
	bool transpose_control = false;
	bool operator==(const ClipScreenFacts&) const = default;
};

/// @brief The most rows one scale-mode change moves on screen: legacy's `kMaxNumAnimatedRows`.
inline constexpr size_t kMaxRowMoves = 12;

/// @brief A row a scale-mode change moved: where it was drawn before and where it is drawn now, in pad rows (either
///        may be off screen).
struct RowMoveFact {
	RowFact fact; ///< the row as itself, with no hidden pitches
	int16_t from = 0;
	int16_t to = 0;
	bool operator==(const RowMoveFact&) const = default;
};

/// @brief One note row of a clip drawn as part of the clip's single row: its colour and its cells over a window.
struct RowCellsFact {
	PadColour colour{}; ///< the row's colour, as a note starting on a square shows it before the velocity
	bool tails = true;  ///< the row's notes draw their tails (the sound sustains)
	RowCells cells;     ///< the notes that decide the row's columns, within the clip's loop
	bool operator==(const RowCellsFact&) const = default;
};

/// @brief Which of a clip's note rows a single-row read covers.
enum class RowSpan : uint8_t {
	All,         ///< every row: the session's row of the clip
	BelowScreen, ///< the rows below the clip screen's bottom pad row at the clip's row scroll
	AboveScreen, ///< the rows above its top pad row
};

/// @brief A run of a clip's note rows by index in its row order, `first` to before `end`.
struct RowIndices {
	int32_t first = 0;
	int32_t end = 0;
	bool operator==(const RowIndices&) const = default;
};

/// @brief The sidebar pads of the pad rows just off the clip screen, below and above it, for a transition's slide:
///        the mute pad and the audition pad of each.
struct OffScreenRows {
	std::array<PadColour, 2> below{};
	std::array<PadColour, 2> above{};
	bool operator==(const OffScreenRows&) const = default;
};

/// The most note starts one `ClipRowFacts::note_starts` read answers.
inline constexpr size_t kMaxNoteStarts = 32;

/// @brief Notes' starts on one row, in ticks, in order.
using NoteStarts = base::FixedVector<uint32_t, kMaxNoteStarts>;

/// @brief What an instrument clip's rows show, answered by the host; every read is by address and changes nothing.
class ClipRowFacts {
public:
	virtual ~ClipRowFacts() = default;
	/// @brief The pad rows of @p clip at row scroll @p y_scroll, 0 at the bottom: none above a kit's last row or below
	///        its first, none where the song holds no such instrument clip.
	[[nodiscard]] virtual std::array<std::optional<RowFact>, 8> rows_on_screen(project::ClipAddress clip,
	                                                                           int32_t y_scroll) const = 0;
	/// @brief The notes that decide @p row's columns between @p edges, within the row's loop; none for no such row.
	[[nodiscard]] virtual RowCells row_cells(project::NoteRowAddress row, const SquareEdges& edges) const = 0;
	/// @brief @p row's squares between @p edges, as a press reads them; all empty for no such row.
	[[nodiscard]] virtual std::array<SquareFact, kClipRowColumns> squares(project::NoteRowAddress row,
	                                                                      const SquareEdges& edges) const = 0;
	/// @brief The starts of @p row's notes from @p from to before @p from + @p length, the first `kMaxNoteStarts` of
	/// them:
	///        a remembered note's, or the notes in a remembered square; none for no such row.
	[[nodiscard]] virtual NoteStarts note_starts(project::NoteRowAddress row, uint32_t from, uint32_t length) const = 0;
	/// @brief @p row's own play position, in ticks, while it plays at a position of its own (its own loop or
	///        direction); none otherwise, when the clip's position stands for it, or stopped.
	[[nodiscard]] virtual std::optional<int32_t> row_live_pos(project::NoteRowAddress row) const = 0;
	/// @brief The sidebar pads of the pad rows just off @p clip's screen at its row scroll; all black for no such clip.
	[[nodiscard]] virtual OffScreenRows off_screen_rows(project::ClipAddress clip) const = 0;
	/// @brief The indices, in the clip's row order, of the note rows of @p clip that @p span covers: what the clip
	/// drawn
	///        as a single row composites. Empty for no such clip.
	[[nodiscard]] virtual RowIndices clip_rows(project::ClipAddress clip, RowSpan span) const = 0;
	/// @brief The @p index th note row of @p clip, in its row order, its cells between @p edges within the clip's loop;
	///        none for no such row.
	[[nodiscard]] virtual std::optional<RowCellsFact> clip_row_cells(project::ClipAddress clip, int32_t index,
	                                                                 const SquareEdges& edges) const = 0;
	/// @brief The colours a clip shown in the keyboard with no notes draws as its single row, a gradient through its
	///        keyboard's pitches; none for any other clip.
	[[nodiscard]] virtual std::optional<std::array<PadColour, kClipRowColumns>>
	keyboard_gradient(project::ClipAddress clip) const = 0;
	/// @brief What the clip screen shows of @p clip; none where the song holds no such instrument clip.
	[[nodiscard]] virtual std::optional<ClipScreenFacts> screen(project::ClipAddress clip) const = 0;
	/// @brief The name of the drum on kit row @p row; none for a melodic row, a row with no drum, or no such row.
	[[nodiscard]] virtual std::optional<std::string> drum_name(project::NoteRowAddress row) const = 0;
	/// @brief The rows of melodic @p clip that the scale-mode change it just made moved onto or off the screen, from
	///        their places at row scroll @p scroll_before (in the mode the clip has left) to their places now, lowest
	///        pitch first: legacy's animated rows. None for a kit or no such clip.
	[[nodiscard]] virtual base::FixedVector<RowMoveFact, kMaxRowMoves> scale_moves(project::ClipAddress clip,
	                                                                               int32_t scroll_before) const {
		(void)clip;
		(void)scroll_before;
		return {};
	}
};

} // namespace deluge::ui::scenes::bind
