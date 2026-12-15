#pragma once

#include "music/accidentals.h"
#include "music/anchor_marker.h"
#include "music/key.h"
#include "music/scale_change.h"
#include "music/western/spelling.h"

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <optional>

/// @file
/// @brief Planning where a scale change moves a scale-mode clip's rows and notes.
///
/// A clip's melodic rows each hold notes at one pitch. A scale change moves every note by destination(); notes whose
/// destination differs from their row's move to another row, and rows landing on one pitch merge. The planner decides;
/// the clip applies its decisions. It reads the rows through a row_source, so nothing is copied, and the usual case (no
/// accidentals anywhere) moves whole rows without looking at a note twice.

namespace deluge::music {

/// @brief A clip's melodic rows as the planner reads them: rows in ascending pitch, each with its notes' markers.
template <class R>
concept row_source = requires(const R& rows, std::size_t row, std::size_t note) {
	{ rows.row_count() } -> std::convertible_to<std::size_t>;
	{ rows.pitch(row) } -> std::convertible_to<int32_t>;
	{ rows.note_count(row) } -> std::convertible_to<std::size_t>;
	{ rows.marker(row, note) } -> std::same_as<AnchorMarker>;
};

/// @brief Where one scale change moves rows and notes.
class RegroupPlanner {
public:
	/// @param old_key           The key before the change.
	/// @param change            The change, copied; its target is the scale after it.
	/// @param handling          What it does with accidentals.
	/// @param pending_transpose A uniform shift in steps the caller applies to every row and to the key's root
	///                          after the change (an in-key transpose does): markers are chosen for the key as it will
	///                          be then.
	RegroupPlanner(const Key& old_key, const ScaleChange& change, AccidentalHandling handling,
	               int32_t pending_transpose = 0);

	/// @brief Whether every row moves as a whole, with no note leaving its row and no marker changing.
	///
	/// So when the change goes by scale degree (no letter mapping), every row is in the old key and lands in the final
	/// one, no note is marked, and the rows stay in strictly ascending order.
	template <row_source R>
	[[nodiscard]] bool moves_whole_rows(const R& rows) const {
		if (change_.letter_mapping()) {
			return false;
		}
		std::optional<int32_t> below;
		for (std::size_t row = 0; row < rows.row_count(); row++) {
			const std::optional<int32_t> moved = whole_row_destination(rows.pitch(row));
			if (!moved || (below && *moved <= *below)) {
				return false;
			}
			for (std::size_t note = 0; note < rows.note_count(row); note++) {
				if (!rows.marker(row, note).is_derived()) {
					return false;
				}
			}
			below = moved;
		}
		return true;
	}

	/// @return Where a row at @p pitch goes when whole rows move (moves_whole_rows()): its degree's shift.
	[[nodiscard]] int32_t whole_row_pitch(int32_t pitch) const;

	/// @brief Where a row goes.
	struct RowPlan {
		NoteDestination unmarked; ///< Where its unmarked notes go: they share an anchor, so a destination.
		int32_t new_pitch;        ///< The row's own new pitch: its unmarked notes', or if all are marked its first's.
	};

	/// @param pitch       The row's pitch.
	/// @param lead_marker The row's first note's marker when every note of the row is marked; none when any is not, or
	///                    the row is empty.
	[[nodiscard]] RowPlan plan_row(int32_t pitch, std::optional<AnchorMarker> lead_marker) const;

	/// @brief Where a note goes, and the marker it then stores.
	struct NoteFate {
		int32_t pitch;
		AnchorMarker marker;
	};

	/// @return The fate of a note with @p marker on the row at @p row_pitch, planned as @p plan. It leaves its row when
	///         its pitch is not @p plan's new_pitch.
	[[nodiscard]] NoteFate fate(int32_t row_pitch, AnchorMarker marker, const RowPlan& plan) const;

	/// @return Whether @p pitch is in the key before the change.
	[[nodiscard]] bool in_old_key(int32_t pitch) const { return western::is_in_key(old_key_.key, pitch); }

private:
	[[nodiscard]] std::optional<int32_t> whole_row_destination(int32_t pitch) const;

	western::SpelledKey old_key_;
	western::SpelledKey final_key_;
	ScaleChange change_;
	AccidentalHandling handling_;
	int32_t pending_transpose_;
};

/// @brief One of the rows that a change lands on one pitch.
struct MergeCandidate {
	bool was_in_scale; ///< Its pitch was in the key before the change.
	std::size_t notes; ///< How many notes it holds.
};

/// @return Whether @p incumbent stays the row that survives a merge with @p challenger: the one that was in the scale,
///         else the one with more notes, else the incumbent.
[[nodiscard]] constexpr bool survives_merge(MergeCandidate incumbent, MergeCandidate challenger) {
	if (incumbent.was_in_scale != challenger.was_in_scale) {
		return incumbent.was_in_scale;
	}
	return challenger.notes <= incumbent.notes;
}

} // namespace deluge::music
