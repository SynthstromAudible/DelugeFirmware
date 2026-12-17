// GENERATED from the PRE-MOVE legacy source, by exactly this command (run from the repo root):
//
//   git show c758fbca5:src/deluge/hid/display/starfield.cpp \
//     | sed -e 's/namespace deluge::hid::display/namespace screensaver_oracle/' \
//           -e 's|} // namespace deluge::hid::display|} // namespace screensaver_oracle|' \
//           -e 's|#include "hid/display/starfield.h"|#include "oracle_starfield.h"|'
//
// Nothing else is edited. This is the ORACLE the src/ui/widgets/oled/starfield.{h,cpp} is compared
// against, frame by frame, in screensaver_scene_spec.cpp -- so it must stay a mechanical
// transcription of the code as it stood before the move, never a copy of the moved code.

/*
 * Copyright © 2026 Synthstrom Audible Limited
 *
 * This file is part of The Synthstrom Audible Deluge Firmware.
 *
 * The Synthstrom Audible Deluge Firmware is free software: you can redistribute it and/or modify it under the
 * terms of the GNU General Public License as published by the Free Software Foundation,
 * either version 3 of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY;
 * without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along with this program.
 * If not, see <https://www.gnu.org/licenses/>.
 */

#include "oracle_starfield.h"
#include <algorithm>
#include <cstddef>
#include <cstdint>

namespace screensaver_oracle {

uint32_t Starfield::nextRandom() {
	rngState_ = rngState_ * 1664525u + 1013904223u;
	return rngState_;
}

float Starfield::nextRandomFloat() {
	return static_cast<float>(nextRandom()) * (1.0f / 4294967296.0f);
}

void Starfield::respawn(Star& star, float z) {
	// Wide 3D range so the projected field still spans the whole panel even at kMaxDepth
	// (factor ~= 0.098): x=+/-256 -> +/-25px, y=+/-100 -> +/-10px.
	star.x = nextRandomFloat() * 512.0f - 256.0f;
	star.y = nextRandomFloat() * 200.0f - 100.0f;
	star.z = z;
}

void Starfield::scatter() {
	for (Star& star : stars_) {
		// Spread across the full depth range rather than all starting at kMaxDepth (as advance()'s
		// respawn does), so the field already looks populated and in motion on the first frame.
		respawn(star, nextRandomFloat() * kMaxDepth + 0.1f);
	}
}

void Starfield::advance() {
	for (Star& star : stars_) {
		star.z -= kZStep;
		if (star.z <= 0.0f) {
			respawn(star, kMaxDepth);
		}
	}
}

Starfield::Projected Starfield::project(size_t i) const {
	const Star& star = stars_[i];
	const float factor = kFov / std::max(star.z, kMinDepth);
	return {
	    .x = static_cast<int32_t>(star.x * factor + kCentreX),
	    // Screen y increases downward, but the star's 3D y is defined with positive-y up (matching
	    // the reference implementation) -- negate to convert between the two conventions.
	    .y = static_cast<int32_t>(-star.y * factor + kCentreY),
	    .size = (star.z < kNearThreshold) ? 2 : 1,
	};
}

} // namespace screensaver_oracle
