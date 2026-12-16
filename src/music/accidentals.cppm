module;

#include <cstdint>

export module deluge.music:accidentals;

import :anchor_marker;
import :scale_change;
import :western.spelling;

/// @file
/// @brief Where a scale change puts each note of a scale-mode clip.
///
/// An accidental is a note whose pitch is outside the key. Each note hangs off an in-key note, its lineage anchor:
/// itself when in key, else the in-key note it is displayed on (accidental_anchor), unless its AnchorMarker says
/// otherwise. A scale change moves the anchor by its degree and the note with it, so an accidental keeps its place
/// next to its anchor; a note squeezed onto a scale note is marked, so that reversing the change splits it out again.
/// A marker may name an anchor no longer in the key: sharpening F to F# leaves a marked F# hanging off F, so that
/// flattening it back puts it where it was.

export namespace deluge::music {

/// @return The in-key note @p pitch hangs off: from @p marker when it stores one, else derived from @p key.
[[nodiscard]] int32_t lineage_anchor(int32_t pitch, AnchorMarker marker, const western::SpelledKey& key);

/// @return The marker that makes @p pitch hang off @p anchor in @p new_key: derived when the key derives @p anchor
///         anyway (or the distance is too far to store), self when @p anchor is @p pitch, else the offset.
[[nodiscard]] AnchorMarker marker_for(int32_t pitch, int32_t anchor, const western::SpelledKey& new_key);

/// @brief What a scale change that moves scale degrees does with accidentals.
enum class AccidentalHandling : uint8_t {
	FollowAnchor, ///< They move with the in-key note they hang off.
	KeepPitch,    ///< They keep their pitch (sharpening or flattening one degree).
};

/// @brief Where a scale change puts a note.
struct NoteDestination {
	int32_t pitch;
	int32_t anchor; ///< The note's lineage anchor after the change.
	/// When not derived, the marker the note must take (a tagged one, which marker_for() cannot work out, as it does
	/// not know the letter) instead of marker_for()'s.
	AnchorMarker forced_marker{};

	/// @param final_key         The key once the change, and the transpose below, are done.
	/// @param pending_transpose A uniform shift in steps the caller is still to apply to every note and to the
	///                          key's root (an in-key transpose does).
	/// @return The marker to store on the note.
	[[nodiscard]] constexpr AnchorMarker marker_under(const western::SpelledKey& final_key,
	                                                  int32_t pending_transpose = 0) const {
		return forced_marker.is_derived() ? marker_for(pitch + pending_transpose, anchor + pending_transpose, final_key)
		                                  : forced_marker;
	}
};

/// @brief Where @p change puts a note at @p pitch with @p marker under @p old_key.
///
/// By letter when @p change has a letter mapping; keeping every pitch when it is an identity (only the scale around
/// the notes changes); else by scale degree, accidentals as @p handling says.
[[nodiscard]] NoteDestination destination(int32_t pitch, AnchorMarker marker, const western::SpelledKey& old_key,
                                          const ScaleChange& change, AccidentalHandling handling);

} // namespace deluge::music
