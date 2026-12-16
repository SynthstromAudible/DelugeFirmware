module;

#include "base/panic.h"

#include <algorithm>
#include <array>
#include <bit>
#include <bitset>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <initializer_list>
#include <iterator>
#include <optional>
#include <ranges>
#include <span>
#include <string_view>
#include <variant>

module deluge.music;

namespace deluge::music {

namespace {

/// @brief The step of degree @p degree of @p scale, or -1 past its count, as the mapper's arithmetic has always read
///        a missing degree.
int32_t step_or_none(PitchClassSet scale, uint8_t degree) {
	const std::optional<uint8_t> step = scale.nth(degree);
	return step ? int32_t{*step} : -1;
}

} // namespace

std::optional<ScaleChange> ScaleMapper::change(PitchClassSet notes, PitchClassSet from, PitchClassSet to) {
	if (notes.scale_size() > to.scale_size() || !notes.is_subset_of(from)) {
		FREEZE_WITH_ERROR("SM01");
		return std::nullopt;
	}
	// The scale of from's size this mapper arrived at before changing on to from, or from itself
	const PitchClassSet initial = initial_transition_scale(from);
	const ScaleChange::Offsets into_initial = initial_offsets(from, initial);
	const PitchClassSet transition_notes = ScaleChange{from, initial, into_initial}.apply_to(notes);
	// New notes, not part of an earlier transition, make the earlier transitions invalid
	if (!transition_notes.is_subset_of(last_transition_notes_)) {
		flush_transition_scales(initial);
	}

	// Step the transition scale to the target's size; each step adds or removes one note without moving any
	PitchClassSet transition = initial;
	uint8_t size = transition.count();
	while (size != to.count()) {
		transition = next_transition_scale(transition_notes, transition, to);
		const uint8_t next_size = transition.count();
		if (next_size == size) {
			FREEZE_WITH_ERROR("SM02"); // no progress
			return std::nullopt;
		}
		size = next_size;
	}
	last_transition_notes_ = transition_notes;
	return ScaleChange{from, to, final_offsets(into_initial, initial, transition, to)};
}

PitchClassSet ScaleMapper::initial_transition_scale(PitchClassSet from) {
	PitchClassSet& stored = transition_scales_.at(from.count());
	if (stored.empty()) {
		stored = from;
	}
	return stored;
}

ScaleChange::Offsets ScaleMapper::initial_offsets(PitchClassSet from, PitchClassSet initial) {
	ScaleChange::Offsets offsets{};
	for (uint8_t degree = 1; degree < from.count(); degree++) {
		offsets.at(degree) = static_cast<int8_t>(step_or_none(initial, degree) - step_or_none(from, degree));
	}
	return offsets;
}

void ScaleMapper::flush_transition_scales(PitchClassSet initial) {
	transition_scales_.fill(PitchClassSet{});
	transition_scales_.at(initial.count()) = initial;
}

ScaleChange::Offsets ScaleMapper::final_offsets(ScaleChange::Offsets offsets, PitchClassSet initial,
                                                PitchClassSet transition, PitchClassSet to) {
	// The initial scale has the source's degrees; the transition scale may have more or fewer, but a note present in
	// both is the same source degree; the target has the transition's degrees.
	for (uint8_t degree = 1; degree < initial.count(); degree++) {
		const auto source_note = static_cast<uint8_t>(step_or_none(initial, degree));
		if (const std::optional<uint8_t> transition_degree = transition.degree_of(source_note)) {
			const auto target_note = static_cast<uint8_t>(step_or_none(to, *transition_degree));
			offsets.at(degree) = static_cast<int8_t>(offsets.at(degree) + target_note - source_note);
		}
	}
	return offsets;
}

PitchClassSet ScaleMapper::next_transition_scale(PitchClassSet notes, PitchClassSet transition, PitchClassSet to) {
	const uint8_t size = transition.count();
	const uint8_t target_size = to.count();
	uint8_t next = size;
	if (size > target_size) {
		next = size - 1;
	}
	else if (target_size > size) {
		next = size + 1;
	}
	PitchClassSet& stored = transition_scales_.at(next);
	if (!stored.empty()) {
		return stored;
	}
	// No transition scale of this size yet: make one up
	PitchClassSet made = transition;
	if (size > target_size) {
		// Drop a note not in use, the highest: dropping lower notes is likelier to change the function of the others.
		// Better still one the target lacks too, which is likelier to keep intervals.
		if (const std::optional<uint8_t> in_neither = made.highest_not_in(notes | to)) {
			made.remove(*in_neither);
		}
		else if (const std::optional<uint8_t> unused = made.highest_not_in(notes)) {
			made.remove(*unused);
		}
	}
	else if (size < target_size) {
		// Add the highest note of the target the transition lacks
		if (const std::optional<uint8_t> missing = to.highest_not_in(transition)) {
			made.add(*missing);
		}
	}
	stored = made;
	return made;
}

} // namespace deluge::music
