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

ScaleChange ScaleChange::shifting(PitchClassSet source, const Offsets& offsets) {
	return {source, ScaleChange{source, source, offsets}.apply_to(source), offsets};
}

int8_t ScaleChange::offset(uint8_t degree) const {
	if (degree >= PitchClassSet::kSize) {
		FREEZE_WITH_ERROR("SC01");
		return 0;
	}
	return offsets_[degree];
}

void ScaleChange::set_offset(uint8_t degree, int8_t by) {
	if (degree >= PitchClassSet::kSize) {
		FREEZE_WITH_ERROR("SC01");
		return;
	}
	offsets_[degree] = by;
}

PitchClassSet ScaleChange::apply_to(PitchClassSet notes) const {
	PitchClassSet moved_notes;
	uint8_t degree = 0;
	for (const uint8_t note : source_) {
		const int32_t moved = note + offsets_[degree];
		if (notes.contains(note) && moved >= 0 && moved < PitchClassSet::kSize) {
			moved_notes.add(static_cast<uint8_t>(moved));
		}
		++degree;
	}
	return moved_notes;
}

bool ScaleChange::is_identity() const {
	return !letter_mapping_ && std::ranges::all_of(offsets_, [](int8_t offset) { return offset == 0; });
}

ScaleChange mode_rotation(PitchClassSet mode, int32_t steps) {
	const int32_t count = mode.count();
	const int32_t rotation = (steps % count + count) % count;
	const int32_t new_root = mode.at(static_cast<uint8_t>(rotation));
	ScaleChange::Offsets offsets{};
	for (int32_t i = 0; i < count; i++) {
		int32_t shift =
		    (mode.at(static_cast<uint8_t>((i + rotation) % count)) - new_root) - mode.at(static_cast<uint8_t>(i));
		if (i >= count - rotation) {
			shift += kStepsPerOctave;
		}
		offsets.at(static_cast<std::size_t>(i)) = static_cast<int8_t>(shift);
	}
	return ScaleChange::shifting(mode, offsets);
}

InKeyTranspose in_key_transpose(PitchClassSet mode, int32_t steps) {
	const int32_t count = mode.count();
	int32_t octaves = 0;
	int32_t root_index = 0;
	if (steps < 0) {
		octaves = ((steps + 1) / count) - 1;
		root_index = ((steps + 1) % count) + count - 1;
	}
	else {
		octaves = steps / count;
		root_index = steps % count;
	}
	return {.change = mode_rotation(mode, steps),
	        .semitones = octave_steps(octaves) + mode.at(static_cast<uint8_t>(root_index))};
}

ScaleChange degree_change(PitchClassSet mode, uint8_t degree, int8_t by) {
	ScaleChange::Offsets offsets{};
	offsets.at(degree) = by;
	return ScaleChange::shifting(mode, offsets);
}

std::optional<ScaleChange> scale_change_to(const Key& key, PitchClassSet target, NotesInUse in_use,
                                           ScaleMapper& mapper) {
	target.add(0);
	if (std::optional<ScaleChange> by_letter = western::letter_change(key, target)) {
		return by_letter;
	}
	// Always count the root as present, so that cycling scales never moves it. The actual notes are used, never the
	// whole scale, so that changes stay reversible across sizes.
	in_use.anchors.add(0);
	const bool nothing_needs_to_move = in_use.pitches.is_subset_of(target) && in_use.pitches.count() > key.mode.count();
	if (nothing_needs_to_move || in_use.anchors.scale_size() > target.scale_size()) {
		return ScaleChange{key.mode, target};
	}
	return mapper.change(in_use.anchors, key.mode, target);
}

} // namespace deluge::music
