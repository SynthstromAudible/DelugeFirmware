#include "music/regroup.h"

namespace deluge::music {

namespace {

MusicalKey final_key_of(MusicalKey key, const ScaleChange& change, int32_t pending_transpose) {
	key.modeNotes = change.target;
	key.rootNote = static_cast<int16_t>(key.rootNote + pending_transpose);
	return key;
}

} // namespace

RegroupPlanner::RegroupPlanner(const MusicalKey& old_key, const ScaleChange& change, AccidentalHandling handling,
                               int32_t pending_transpose)
    : old_key_(old_key), final_key_(final_key_of(old_key, change, pending_transpose)), change_(change),
      handling_(handling), pending_transpose_(pending_transpose) {
}

std::optional<int32_t> RegroupPlanner::whole_row_destination(int32_t pitch) const {
	const int8_t degree = old_key_.key.degreeOf(pitch);
	if (degree < 0) {
		return std::nullopt;
	}
	const int32_t moved = pitch + change_.offsets[static_cast<uint8_t>(degree)];
	if (!is_in_key(final_key_.key, moved + pending_transpose_)) {
		return std::nullopt;
	}
	return moved;
}

int32_t RegroupPlanner::whole_row_pitch(int32_t pitch) const {
	return pitch + change_.offsets[static_cast<uint8_t>(old_key_.key.degreeOf(pitch))];
}

RegroupPlanner::RowPlan RegroupPlanner::plan_row(int32_t pitch, std::optional<AnchorMarker> lead_marker) const {
	const NoteDestination unmarked = destination(pitch, AnchorMarker::derived(), old_key_, change_, handling_);
	const int32_t new_pitch =
	    lead_marker ? destination(pitch, *lead_marker, old_key_, change_, handling_).pitch : unmarked.pitch;
	return {.unmarked = unmarked, .new_pitch = new_pitch};
}

RegroupPlanner::NoteFate RegroupPlanner::fate(int32_t row_pitch, AnchorMarker marker, const RowPlan& plan) const {
	const NoteDestination d =
	    marker.is_derived() ? plan.unmarked : destination(row_pitch, marker, old_key_, change_, handling_);
	return {.pitch = d.pitch, .marker = d.marker_under(final_key_, pending_transpose_)};
}

} // namespace deluge::music
