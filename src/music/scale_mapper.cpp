#include "music/scale_mapper.h"
#include "base/panic.h"

namespace deluge::music {

namespace {

/// @brief The step of degree @p degree of @p scale, or -1 past its count, as the mapper's arithmetic has always read
///        a missing degree.
int32_t step_or_none(PitchClassSet scale, uint8_t degree) {
	const std::optional<uint8_t> step = scale.nth(degree);
	return step ? int32_t{*step} : -1;
}

} // namespace

bool oops(const char* msg) {
	FREEZE_WITH_ERROR(msg);
	return false;
}

bool ScaleMapper::computeChangeFrom(PitchClassSet notes, PitchClassSet sourceScale, PitchClassSet targetScale,
                                    ScaleChange& changes) {
	if (notes.scale_size() > targetScale.scale_size() || !notes.is_subset_of(sourceScale)) {
		return oops("SM01");
	}
	changes.source = sourceScale;
	changes.target = targetScale;
	// If we've previously converted from a scale with different size, this is the scale in which we
	// arrived at current scale size before converting to whatever scale we're in now. If we don't have
	// a different scale size in our history, this is same as source scale.
	PitchClassSet initialScale = initialTransitionScale(sourceScale);
	// Compute changes[] needed to go from into transition scale.
	computeInitialChanges(sourceScale, initialScale, changes);
	// Tranform notes into the transition scale.
	PitchClassSet transitionNotes = changes.apply_to(notes);
	// If we've added new notes not part of a previous transition, we need to flush out
	// the earlier transitions: they're no longer valid.
	if (!transitionNotes.is_subset_of(lastTransitionNotes)) {
		flushTransitionScaleStore(initialScale);
	}

	PitchClassSet transitionScale = initialScale;
	// Step the transition scale until it is the same size as target scale.
	uint8_t size = transitionScale.count();
	while (size != targetScale.count()) {
		// Each step should only add or remove one note from the scale: we don't need
		// to think about changes[] because the notes aren't _moving_, which is alo why
		// we don't need to update transitionNotes.
		transitionScale = nextTransitionScale(transitionNotes, transitionScale, targetScale);
		uint8_t newSize = transitionScale.count();
		if (newSize == size) {
			// Bail out if we don't make progesss.
			return oops("SM02");
		}
		else {
			size = newSize;
		}
	}
	// Store the final transition notes, so we know if we need to flush the transition scale store.
	lastTransitionNotes = transitionNotes;

	// Now compute the changes needed to go from transitionScale of correct size to the target
	// scale.
	computeFinalChanges(initialScale, transitionScale, targetScale, changes);
	return true;
}

PitchClassSet ScaleMapper::initialTransitionScale(PitchClassSet sourceScale) {
	uint8_t size = sourceScale.count();
	PitchClassSet mode = transitionScaleStore[size];
	if (mode.empty()) {
		mode = transitionScaleStore[size] = sourceScale;
	}
	return mode;
}

void ScaleMapper::computeInitialChanges(PitchClassSet sourceScale, PitchClassSet initialScale, ScaleChange& changes) {
	// Zero the root offset
	changes.offsets[0] = 0;
	uint8_t size = sourceScale.count();
	// Set the semitone offsets to go from source to the initial transition scale
	for (uint8_t degree = 1; degree < size; degree++) {
		changes.offsets[degree] =
		    static_cast<int8_t>(step_or_none(initialScale, degree) - step_or_none(sourceScale, degree));
	}
	// Zero out the tail end.
	for (uint8_t degree = size; degree < PitchClassSet::kSize; degree++) {
		changes.offsets[degree] = 0;
	}
}

void ScaleMapper::flushTransitionScaleStore(PitchClassSet initialScale) {
	for (PitchClassSet& transitionScale : transitionScaleStore) {
		transitionScale.clear();
	}
	transitionScaleStore[initialScale.count()] = initialScale;
}

void ScaleMapper::computeFinalChanges(PitchClassSet initialScale, PitchClassSet transitionScale,
                                      PitchClassSet targetScale, ScaleChange& changes) {
	// Initial scale has the same number of scale degrees as actual source scale.
	//
	// Transition scale may have more or less scale degrees, but if the same _note_ is present in
	// both init and transition, it refers to the same source scale degree.
	//
	// Target scale has the same number of scale degrees as transition.
	//
	// Bit of debugging prints left out in commented form. This function is a key place to instrument
	// if you want to understand what's going on.
	/*
	    std::cerr << "source=" << source << std::endl;
	    std::cerr << "transition=" << transition << std::endl;
	    std::cerr << "target=" << target << std::endl;
	*/
	for (uint8_t sourceDegree = 1; sourceDegree < initialScale.count(); sourceDegree++) {
		uint8_t sourceNote = step_or_none(initialScale, sourceDegree);
		if (const std::optional<uint8_t> transitionDegree = transitionScale.degree_of(sourceNote)) {
			uint8_t targetNote = step_or_none(targetScale, *transitionDegree);
			// PitchClassSet x, y; x.add(sourceNote); y.add(targetNote);
			// std::cerr << "mapping degree " << (int)sourceDegree << " to " << (int)transitionDegree << " as " << x <<
			// " -> " << y << std::endl;
			changes.offsets[sourceDegree] =
			    static_cast<int8_t>(changes.offsets[sourceDegree] + targetNote - sourceNote);
		}
	}
}

PitchClassSet ScaleMapper::nextTransitionScale(PitchClassSet notes, PitchClassSet transitionScale,
                                               PitchClassSet targetScale) {
	uint8_t ss = transitionScale.count();
	uint8_t ts = targetScale.count();
	uint8_t next = ss;
	if (ss > ts) {
		next = ss - 1;
	}
	else if (ts > ss) {
		next = ss + 1;
	}
	PitchClassSet nextScale = transitionScaleStore[next];
	if (nextScale.empty()) {
		// No transition mode for this size, let's make one up.
		nextScale = transitionScale;
		if (ss > ts) {
			// Drop an unused note.
			//
			// *** We can drop any note that isn't in notes. ***
			//
			// It is better to drop high notes than low notes: the lower
			// you drop the more likely you are to change the function of
			// other notes. (You're still going to change the function regularly,
			// but _sometimes_ this will avoid it.)
			//
			// Another trick is to try to pick notes that aren't used in
			// the target scale either: this way we're more likely to preserve
			// intervals. (We're still going to change intervals, but _sometimes_
			// this will avoid it.)
			if (const std::optional<uint8_t> in_neither = nextScale.highest_not_in(notes | targetScale)) {
				nextScale.remove(*in_neither);
			}
			else if (const std::optional<uint8_t> unused = nextScale.highest_not_in(notes)) {
				nextScale.remove(*unused);
			}
		}
		else if (ss < ts) {
			// Add highest note of target scale we don't already have.
			if (const std::optional<uint8_t> missing = targetScale.highest_not_in(transitionScale)) {
				nextScale.add(*missing);
			}
		}
		transitionScaleStore[next] = nextScale;
	}
	return nextScale;
}

} // namespace deluge::music
