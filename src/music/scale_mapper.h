#pragma once

#include "music/pitch_class_set.h"
#include "music/scale_change.h"

#include <cstdint>

namespace deluge::music {

class ScaleMapper {
public:
	/// @brief Compute the ScaleChange that takes the notes in use from @p sourceScale to @p targetScale.
	///
	/// In production code freezes with error if the scale change cannot be computed; for testing
	/// purposes returns false.
	///
	/// The computed ScaleChanges are such that as long as no new notes are added, all transitions
	/// are reversible.
	///
	/// @param notes       The notes currently in use.
	/// @param sourceScale The scale being left.
	/// @param targetScale The scale being entered.
	/// @param changes     Receives the computed change.
	/// @return True if the change was computed; false if it could not be (test builds only).
	bool computeChangeFrom(PitchClassSet notes, PitchClassSet sourceScale, PitchClassSet targetScale,
	                       ScaleChange& changes);

private:
	/// Stores the transition notes from the last computed scale change.
	PitchClassSet lastTransitionNotes;
	/// Indexed by scale size (number of notes, 1 to PitchClassSet::kSize), storing the transition scale for that size.
	/// Index 0 is unused.
	///
	/// Note: we include 12 tone scales both for simplicity, and in order to support 12-tone scales with
	/// bent notes.
	PitchClassSet transitionScaleStore[PitchClassSet::kSize + 1]{};
	PitchClassSet initialTransitionScale(PitchClassSet sourceScale);
	static void computeInitialChanges(PitchClassSet sourceScale, PitchClassSet initialScale, ScaleChange& changes);
	void flushTransitionScaleStore(PitchClassSet initialScale);
	static void computeFinalChanges(PitchClassSet initialScale, PitchClassSet transitionScale,
	                                PitchClassSet targetScale, ScaleChange& changes);
	PitchClassSet nextTransitionScale(PitchClassSet notes, PitchClassSet transitionScale, PitchClassSet targetScale);
};

} // namespace deluge::music
