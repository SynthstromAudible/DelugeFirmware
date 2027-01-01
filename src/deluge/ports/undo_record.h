#pragma once

/// @file
/// @brief Where each undo step was made and what the user saw then, kept by the UI per step so an undo or a redo can
///        take the user back there. The engine's steps hold none of it: the logger names each step by its id, tells
///        the UI when one opens, changes, goes and reverts, and the UI keeps this record in step with it.

#include "ports/view.h"

import std.compat;

namespace deluge::gui::ui {

/// @brief One clip's view state as a step keeps it: undo and redo bring it back where the clip is.
struct ClipViewMemo {
	uint32_t clip = 0;                     ///< the clip, by its id
	std::array<int32_t, 2> y_scroll{};     ///< the clip view's vertical scroll, before and after the step
	bool affect_entire = false;            ///< the gold knobs act on the whole clip
	bool wrap_editing = false;             ///< edits wrap across screens
	uint32_t wrap_edit_level = 0;          ///< the wrap's width, in ticks
	std::optional<uint32_t> selected_drum; ///< a kit's selected row, by its drum's id; none for no row
	/// The step's edit moved the scroll as part of its write (a scale change keeps the rows on screen): every revert
	/// puts it back, one that does not navigate too, as it puts back the rows it keeps in place
	bool edit_moved_y_scroll = false;
};

/// @brief What the user saw around one step. A pair is the value before the step (index 0) and after it (index 1).
struct UndoView {
	std::optional<deluge::ports::view::RootKind> root; ///< the root view the step was made under; none for none
	std::array<int32_t, 2> clip_x_scroll{};            ///< the clip views' horizontal scroll, in ticks
	std::array<int32_t, 2> clip_x_zoom{};              ///< the clip views' zoom, in ticks per square
	std::array<int32_t, 2> song_y_scroll{};            ///< the song view's rows' scroll, pending overdubs left out
	std::array<int32_t, 2> arranger_x_scroll{};        ///< the arranger's horizontal scroll, in ticks
	std::array<int32_t, 2> arranger_y_scroll{};        ///< the arranger's rows' scroll
	std::array<int32_t, 2> arranger_x_zoom{};          ///< the arranger's zoom, in ticks per square
	bool affect_entire = false;                        ///< the song view's affect-entire, as the step opened
	bool triplets_on = false;                          ///< triplets, as the step opened
	uint32_t triplets_level = 0;                       ///< the triplet's length in ticks, as the step opened
	std::vector<ClipViewMemo> clips;                   ///< each instrument clip's view state, as the step opened
};

/// @brief The UI's record of the undo steps there are, by step id: it holds one entry per step the logger holds,
///        never more, as the logger tells it of each step that goes.
class UndoRecord {
public:
	/// @brief Takes @p view as step @p step's, in place of any it had. Throws, keeping what it held, when there is no
	///        room.
	/// @return The entry.
	UndoView& add(uint32_t step, UndoView view);
	/// @return Step @p step's entry, or null when the record has none.
	[[nodiscard]] UndoView* find(uint32_t step);
	[[nodiscard]] const UndoView* find(uint32_t step) const;
	/// @brief Drops step @p step's entry.
	void forget(uint32_t step);
	/// @return The bytes step @p step's entry holds, its clips' states included.
	[[nodiscard]] std::size_t memory_bytes(uint32_t step) const;
	/// @return How many steps the record holds.
	[[nodiscard]] std::size_t size() const { return entries_.size(); }

private:
	/// By step id, ascending: the logger numbers its steps as it opens them.
	std::vector<std::pair<uint32_t, UndoView>> entries_;
};

} // namespace deluge::gui::ui
