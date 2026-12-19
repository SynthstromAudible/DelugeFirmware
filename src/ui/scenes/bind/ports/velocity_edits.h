#pragma once

/// @file
/// @brief The automation view's velocity editor: what it reads of a row's squares, and the velocity writes beyond the
///        base's `NoteWrites::place` and `remove`.
///
/// Velocities are MIDI velocities, 1..127 in a `uint8_t` (0 for none); none is fixed point. Ticks are the clip's.

#include "project/clip_address.h"
#include "project/note_address.h"
#include "project/note_params.h"
#include "ui/scenes/bind/ports/automation_types.h"
#include "ui/scenes/bind/ports/note_edits.h"

import std.compat;

namespace deluge::ui::scenes::bind {

/// @brief The columns the velocity editor shows.
inline constexpr size_t kVelocityColumns = 16;

/// @brief How a row's square shows in a column: no note, a note starting at its start, notes starting in it otherwise
///        (several, or one off its start), or a note's tail reaching into it.
enum class SquareKind : uint8_t { None, Head, Blurred, Tail };

/// @brief The notes a fold column reaches: every note starting in `[pos, end)` in every row of @p clip whose loop is
///        longer than `pos`.
struct FoldStep {
	project::ClipAddress clip{};
	uint32_t pos = 0; ///< ticks: the column's start
	uint32_t end = 0; ///< ticks: the next column's start
	bool operator==(const FoldStep&) const = default;
};

/// @brief One square of a row at the clip's navigation.
struct VelocitySquare {
	SquareKind kind = SquareKind::None;
	/// The highest velocity of the notes starting in it (a head's or a blurred square's), or of the note whose tail
	/// reaches into it; 0 with none.
	uint8_t highest = 0;
	/// The notes it holds: a head's or a tail's note (`length` 0), else the square's span.
	project::NoteSpan notes{};
	uint32_t start = 0;       ///< ticks: the square's start
	uint32_t width = 0;       ///< ticks: the square's width, cut at the row's loop
	uint32_t note_length = 0; ///< ticks: a head's or a tail's note's length
	uint32_t first_note = 0;  ///< ticks: the first note's start (a tail's note's)
	bool operator==(const VelocitySquare&) const = default;
};

/// @brief One row's squares across the editor's columns.
struct VelocityRow {
	std::array<VelocitySquare, kVelocityColumns> squares{};
	/// Each column past the row's loop: no square, the undefined area drawn over it.
	std::array<bool, kVelocityColumns> past_end{};
	bool operator==(const VelocityRow&) const = default;
};

/// @brief One row's bar in one fold column: its square there, the highest velocity of that square's notes (as
///        `VelocitySquare::highest`) and the row's colour index, which `widgets::grid::note_row_colour` turns into the
///        colour the clip screens draw the row in (its pitch for a melodic row or its place in the kit for a kit row,
///        plus the clip's colour offset and the row's own).
struct FoldBar {
	uint8_t x = 0;
	SquareKind kind = SquareKind::None;
	uint8_t highest = 0;
	int32_t hue_index = 0;
	bool operator==(const FoldBar&) const = default;
};

/// @brief Where a fold's bars are handed, row by row in the clip's row order.
class FoldBars {
public:
	virtual void add(const FoldBar& bar) = 0;

protected:
	~FoldBars() = default;
};

/// @brief The fold's columns at the clip's navigation: each column's start (and the next one's, so column x spans
///        `[starts[x], starts[x + 1])`), and the columns past the clip's longest row or undefined in the triplets view.
struct FoldLayout {
	std::array<uint32_t, kVelocityColumns + 1> starts{};
	std::array<bool, kVelocityColumns> past_end{};
	bool operator==(const FoldLayout&) const = default;
};

/// @brief A square's notes scaled: their mean velocity after (truncated), which a held press auditions, and what the
///        readout shows of them.
struct ScaledVelocity {
	uint8_t mean = 0;
	SeenVelocity seen; ///< the velocity; mixed for more than one note; none for a mean of 0
	bool operator==(const ScaledVelocity&) const = default;
};

/// @brief A square's notes scaled so their highest becomes `highest`: one step of a ramp.
struct ScaledSquare {
	project::NoteSpan square{};
	uint8_t highest = 0;
	bool operator==(const ScaledSquare&) const = default;
};

/// @brief A fold column's notes scaled so their highest becomes `highest`: one step of the fold's ramp.
struct ScaledStep {
	FoldStep step{};
	uint8_t highest = 0;
	bool operator==(const ScaledStep&) const = default;
};

/// @brief What the velocity editor shows, read by address at a navigation.
class VelocityFacts {
public:
	virtual ~VelocityFacts() = default;
	/// @return @p row's squares over @p window; every square `None` for a pitch with no row yet.
	[[nodiscard]] virtual VelocityRow row_squares(project::RowAddress row, LaneWindow window) const = 0;
	/// @return @p clip's instrument's default velocity (the screen's value with nothing held, a new note's velocity).
	[[nodiscard]] virtual uint8_t default_velocity(project::ClipAddress clip) const = 0;
	/// @return The screen's second line for @p row: a melodic row's note name, a kit row's drum name ("NONE" for a row
	///         with no drum), or, with no row selected, "(Select Note)" or "(Select Drum)".
	[[nodiscard]] virtual std::string row_name(project::ClipAddress clip,
	                                           std::optional<project::RowAddress> row) const = 0;
	/// @return How many rows @p clip scrolls so its kit's selected drum's row sits on display row @p y; none for a
	///         melodic clip, a kit with no drum selected, or a drum already there.
	[[nodiscard]] virtual std::optional<int32_t> scroll_to_selected_drum(project::ClipAddress clip,
	                                                                     uint8_t y) const = 0;
	/// @return The row pad row @p y shows on @p clip: its address, or a melodic pad row's pitch with none.
	[[nodiscard]] virtual project::RowAddress row_at(project::ClipAddress clip, uint8_t y) const = 0;
	/// @return @p clip's fold columns over @p window.
	[[nodiscard]] virtual FoldLayout fold_layout(project::ClipAddress clip, LaneWindow window) const = 0;
	/// @brief Every bar of @p clip's fold into @p into: each row with notes, in row order, its squares at the clip's
	///        navigation over its own loop, a column with no square there skipped.
	virtual void fold_bars(project::ClipAddress clip, FoldBars& into) const = 0;
};

/// @brief The velocity editor's writes. Every write opens or joins the hold's open `NOTE_EDIT` undo step, the step a
///        hold's `NoteWrites::place` and `remove` join; `end_step` closes it. A wrap-editing clip's copies on its other
///        screens change too.
class VelocityEdits {
public:
	virtual ~VelocityEdits() = default;
	/// @brief Set the note @p note names (`length` 0) to @p velocity outright.
	/// @return What the readout shows of it (none for a velocity of 0); none when no note there changed.
	virtual std::optional<SeenVelocity> set(project::NoteSpan note, uint8_t velocity) = 0;
	/// @brief Scale @p square's notes so their highest becomes @p highest, ratios kept: each `v * highest / top`, top
	///        their highest before, rounded half away from zero exactly and clamped to 1..127.
	/// @return The notes scaled; none with no note there.
	virtual std::optional<ScaledVelocity> scale(project::NoteSpan square, uint8_t highest) = 0;
	/// @brief Scale every note @p step reaches so their highest becomes @p highest: one scale over every row, so the
	///        rows keep their ratios to each other.
	virtual void scale_step(FoldStep step, uint8_t highest) = 0;
	/// @brief A ramp: each of @p squares (head or blurred, left to right) scaled as `scale` scales it, its step's
	///        velocity the caller's.
	virtual void ramp(std::span<const ScaledSquare> squares) = 0;
	/// @brief The fold's ramp: each of @p steps (columns with a note starting, left to right) scaled as `scale_step`.
	virtual void ramp_steps(std::span<const ScaledStep> steps) = 0;
	/// @brief Add @p offset to every note @p step reaches, and to each copy wrap editing spans, each from its own
	///        velocity and clamped to 1..127. @return The highest after; none with no note.
	virtual std::optional<uint8_t> nudge_step(FoldStep step, int32_t offset) = 0;
	/// @brief The note editor's row cleared of its notes and their sequence, as one step of its own. Its automation
	///        stays.
	/// @return Whether the row was there to clear.
	virtual bool clear_row(project::NoteRowAddress row) = 0;
	/// @brief Close the open step: the hold that made it has ended.
	virtual void end_step() = 0;
};

} // namespace deluge::ui::scenes::bind
