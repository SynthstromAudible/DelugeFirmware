#pragma once
/// @file
/// @brief The built-in scales by stable id, for specs: `preset("blues")` and `preset_steps("blues")`.

#include "music/pitch_class_set.h"
#include "music/scales.h"

#include <cstddef>
#include <string_view>

namespace deluge::test {

/// @brief The built-in scale whose stable id is @p id; a spec naming a missing id fails loudly
/// (std::bad_optional_access).
inline music::ScaleId preset(std::string_view id) {
	return music::built_in_scales().find(id).value();
}

/// @brief The steps of the built-in scale whose stable id is @p id.
inline music::PitchClassSet preset_steps(std::string_view id) {
	return music::built_in_scales().get(preset(id)).steps;
}

/// @brief The built-in scale at place @p index in menu order.
inline music::ScaleId preset_at(std::size_t index) {
	return music::built_in_scales().at(index).value();
}

/// @brief The display name of the built-in scale at place @p index in menu order.
inline std::string_view preset_name(std::size_t index) {
	return music::built_in_scales().get(preset_at(index)).name;
}

/// @brief How many built-in scales there are.
inline std::size_t preset_count() {
	return music::built_in_scales().size();
}

} // namespace deluge::test
