#pragma once

/// @file
/// @brief The automation editor's lane edits, by address: a region written, a two-pad line, a shift, the clears, the
///        copy and paste, and a MIDI owner's CC name.
///
/// Q-format: a knob position is a plain integer, the display position less 64 (`automation::ValueScale`'s units; not
/// fixed point). The lane's stored word (Q31, Q30 for a cable's depth) is the host's, converted there through the
/// param's knob mapping. Positions and lengths are in ticks.

#include "project/interpolation.h"
#include "project/note_params.h"
#include "project/param_address.h"
#include "ui/scenes/bind/ports/automation_types.h"

#include <cstdint>
#include <optional>
#include <string_view>

namespace deluge::ui::scenes::bind {

/// @brief A region of a lane, in ticks.
struct LaneRegion {
	int32_t pos = 0;
	int32_t length = 0;
	bool operator==(const LaneRegion&) const = default;
};

/// @brief A point of a linear fill: a pad, by its column, and its knob position.
struct LanePoint {
	int32_t pos = 0;  ///< the tick of the pad's column's left edge
	int32_t knob = 0; ///< knob position (`ValueScale`'s units; not fixed point)
	bool operator==(const LanePoint&) const = default;
};

/// @brief The automation editor's lane edits, each one Edit and one undo step as `main` files it; the host raises the
///        popups `main` raises. A write (a region, a line, the knobs' region, a paste) onto a cable its sound does not
///        hold yet makes the cable inside the write's own step, so one undo takes back both; where the cable cannot be
///        made nothing is written and no step opens.
class AutomationEdits {
public:
	virtual ~AutomationEdits() = default;
	/// @brief @p region set to @p knob, a node pinned on each side at the lane's value there with that node's own
	///        interpolation; the region itself joins by @p interpolation.
	virtual void write_region(const project::ParamAddress& address, LaneRegion region, int32_t knob,
	                          project::Interpolation interpolation) = 0;
	/// @brief A straight line between two pads of @p window's columns, both ends pinned (a two-pad range): @p from
	///        and @p to each name a pad by its column's left edge and its knob position; the line runs from the first
	///        column's first node to the second column's last, the columns between keyed on it and joined by
	///        @p interpolation. Nothing is written when the second column starts past the effective length.
	virtual void fill_linear(const project::ParamAddress& address, LanePoint from, LanePoint to, LaneWindow window,
	                         project::Interpolation interpolation) = 0;
	/// @brief The knobs' region of the lane set to @p knob, as a gold knob turned with no pad held writes it: the
	///        region the knobs act on (the playhead's while the song plays, else the whole clip), joined as a step,
	///        the owner's instrument marked edited. Nothing is written where the knobs are on another owner.
	virtual void write_at_knobs(const project::ParamAddress& address, int32_t knob) = 0;
	/// @brief The cable a shortcut lane names made in its sound, its depth zero, as a pad of the param editor that
	///        writes nothing makes it; recorded as a parameter change. Nothing happens where the lane is held already,
	///        is no cable, or the sound's cables are full.
	virtual void make_lane(const project::ParamAddress& address) = 0;
	/// @brief The editor's first pad held: the UI holds its notes-pressed mode until `end_hold`, as the legacy readers
	///        of the UI's mode (SELECT, the menus, the global buttons) decide from it.
	virtual void begin_hold() = 0;
	/// @brief The editor's last held pad let go: the gesture's undo step closed, so the next press opens its own, the
	///        knobs back on the whole clip, and the notes-pressed mode over.
	virtual void end_hold() = 0;
	/// @brief The horizontal encoder's button held (@p held) or let go: the UI holds its horizontal-encoder mode while
	/// it
	///        is, as the legacy readers of the UI's mode (the play cursor's follow, BACK) decide from it.
	virtual void x_hold(bool held) { (void)held; }
	/// @brief The lane shifted by @p ticks (Y_ENC + a horizontal turn), wrapping at the effective length.
	virtual void shift(const project::ParamAddress& address, int32_t ticks) = 0;
	/// @brief The lane's automation cleared, its current value kept (BACK + X_ENC in the editor, SHIFT + a gold
	///        knob's push); "Automation deleted".
	virtual void clear(const project::ParamAddress& address) = 0;
	/// @brief Every lane @p owner has, cleared (BACK + X_ENC on the overview); "Automation cleared".
	virtual void clear_all(const LaneOwner& owner) = 0;
	/// @return Whether anything was copied ("Automation copied" / "No automation to copy").
	virtual bool copy(const project::ParamAddress& address, LaneWindow window) = 0;
	/// @return Whether anything was pasted ("No automation to paste" otherwise).
	virtual bool paste(const project::ParamAddress& address, LaneWindow window) = 0;
	/// @brief A MIDI owner's name for @p cc set; false refuses it and keeps the editor open.
	virtual bool rename_cc(const LaneOwner& owner, uint8_t cc, std::string_view name) = 0;
	/// @brief The note param a select turn of @p offset over the note editor's held notes or auditioned row edits:
	///        the one whose popup is up, else probability for a turn down and iterance for a turn up; none for no turn
	///        with neither up. The clip views' own choice, one body for both.
	[[nodiscard]] virtual std::optional<project::NoteParam> probability_or_iterance(int32_t offset) const = 0;
	/// @brief The row param the same turn edits over an auditioned row alone: the row's probability or iterance.
	[[nodiscard]] virtual std::optional<project::RowParam> row_probability_or_iterance(int32_t offset) const = 0;
};

} // namespace deluge::ui::scenes::bind
