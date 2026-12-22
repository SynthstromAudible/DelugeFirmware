#pragma once

import std.compat;
import deluge.base.numeric.fixed_point;

namespace deluge::project {

/// @brief A [0, 1] fraction as the Q31 a song file holds: truncated, saturating at the largest Q31.
/// @param fraction The fraction.
/// @return Its Q31.
[[nodiscard]] inline int32_t q31_of(float fraction) {
	// A song file holds the word, not the type.
	return base::numeric::from_float<31>(fraction).raw();
}

/// @brief A file's Q31 as the [0, 1] fraction a record holds.
/// @param q31 The Q31.
/// @return Its fraction.
[[nodiscard]] inline float fraction_of(int32_t q31) {
	// A song file's word, read as the type.
	return base::numeric::to_float(base::numeric::Q<31>::from_raw(q31));
}

} // namespace deluge::project
