module;

#include "base/panic.h"

#include <algorithm>
#include <array>
#include <bit>
#include <bitset>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <initializer_list>
#include <iterator>
#include <limits>
#include <optional>
#include <ranges>
#include <span>
#include <string_view>
#include <variant>

module deluge.music;

namespace deluge::music {

namespace {

Key final_key_of(Key key, const ScaleChange& change, int32_t pending_transpose) {
	key.mode = change.target();
	key.root = static_cast<int16_t>(key.root + pending_transpose);
	return key;
}

} // namespace

RegroupPlanner::RegroupPlanner(const Key& old_key, const ScaleChange& change, AccidentalHandling handling,
                               int32_t pending_transpose)
    : old_key_(old_key), final_key_(final_key_of(old_key, change, pending_transpose)), change_(change),
      handling_(handling), pending_transpose_(pending_transpose) {
}

std::optional<int32_t> RegroupPlanner::whole_row_destination(int32_t pitch) const {
	const std::optional<uint8_t> degree = old_key_.key.degree_of(pitch);
	if (!degree) {
		return std::nullopt;
	}
	const int32_t moved = pitch + change_.offset(*degree);
	if (!western::is_in_key(final_key_.key, moved + pending_transpose_)) {
		return std::nullopt;
	}
	return moved;
}

int32_t RegroupPlanner::whole_row_pitch(int32_t pitch) const {
	// moves_whole_rows() found every row in the key; a row outside it would stay where it is
	const std::optional<uint8_t> degree = old_key_.key.degree_of(pitch);
	return degree ? pitch + change_.offset(*degree) : pitch;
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
