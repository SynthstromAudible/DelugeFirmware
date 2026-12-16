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

/// @brief The step of degree @p degree of @p mode, which has at least @p degree + 1 steps.
int32_t step_at(PitchClassSet mode, int32_t degree) {
	return mode.at(static_cast<uint8_t>(degree));
}

/// @brief The degree of the highest step of @p mode at or below @p pc (0 when only the root is).
int32_t degree_at_or_below(PitchClassSet mode, int32_t pc) {
	int32_t position = 0;
	int32_t degree = 0;
	for (const uint8_t step : mode) {
		if (step > pc) {
			break;
		}
		position = degree++;
	}
	return position;
}

/// @brief +1 for up, -1 for down.
constexpr int32_t sign_of(Direction direction) {
	return direction == Direction::Up ? 1 : -1;
}

} // namespace

uint8_t Key::interval_of(int32_t note) const {
	return pitch_class(note - root);
}

std::optional<uint8_t> Key::degree_of(int32_t note) const {
	return mode.degree_of(interval_of(note));
}

int32_t Key::scale_position(int32_t note) const {
	const int32_t from_root = note - root;
	const int32_t steps = mode.count();
	return degree_at_or_below(mode, pitch_class(from_root)) + (octave_of(from_root) * steps) + root;
}

int32_t Key::note_at(int32_t position) const {
	const int32_t steps = mode.count();
	const int32_t from_root = position - root;
	int32_t degree = from_root % steps;
	if (degree < 0) {
		degree += steps;
	}
	const int32_t octave = (from_root - degree) / steps;
	return shift_octaves(step_at(mode, degree), octave) + root;
}

int32_t Key::step_in_key(int32_t note, Direction direction, Wrap wrap) const {
	const int32_t steps = mode.count();
	const int32_t from_root = note - root;
	int32_t octave = octave_of(from_root);
	int32_t degree = degree_at_or_below(mode, pitch_class(from_root)) + sign_of(direction);
	if (degree >= steps) {
		degree -= steps;
		octave += wrap == Wrap::None ? 1 : 0;
	}
	else if (degree < 0) {
		degree += steps;
		octave -= wrap == Wrap::None ? 1 : 0;
	}
	return shift_octaves(step_at(mode, degree), octave) + root;
}

int32_t Key::step_chromatic(int32_t note, Direction direction, Wrap wrap) const {
	if (wrap == Wrap::None) {
		return note + sign_of(direction);
	}
	const int32_t from_root = note - root;
	return shift_octaves(pitch_class(pitch_class(from_root) + sign_of(direction)), octave_of(from_root)) + root;
}

bool Key::can_shift_mode_note(int16_t position_in_octave, int8_t offset) const {
	const int32_t steps = mode.count();
	const int32_t step = step_at(mode, position_in_octave);
	constexpr int32_t kTop = kStepsPerOctave - 1;
	if (position_in_octave == 0 && offset == -1) {
		// The root moves down only when the top step isn't directly below it
		return step_at(mode, steps - 1) < kTop;
	}
	if (offset == 1) {
		const bool top = position_in_octave == steps - 1;
		return step < kTop && (top || step_at(mode, position_in_octave + 1) > step + 1);
	}
	if (offset == -1) {
		return step > 1 && step_at(mode, position_in_octave - 1) < step - 1;
	}
	return false;
}

ScaleChoice Key::scale_choice() const {
	if (const std::optional<ScaleId> preset = scale_in(built_in_scales())) {
		return *preset;
	}
	return UserScale{};
}

} // namespace deluge::music
