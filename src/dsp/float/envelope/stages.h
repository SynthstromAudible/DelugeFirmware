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
#pragma once
#pragma once

#include "dsp/core/sample.h"
#include "dsp/float/envelope/curve.h"

/// @file
/// @brief The rules of an envelope's stages that every stepper of a Program shares: where a stage entered from a level
/// begins, the level a gate-on starts from, and whether a gate-off enters the release. fp::Envelope steps a program a
/// sample at a time and EnvBank a block at a time; both enter their stages here, so the two agree.
namespace deluge::dsp::fp::stages {

/// @brief Where a timed stage begins.
struct Entry {
	f32 hi;   ///< Its phase, 0 to 1.
	f32 lo;   ///< What the phase rounds off.
	f32 from; ///< The level its curve starts from (0 for a stage resumed on its curve).
	f32 left; ///< The samples left of it.
	f32 end;  ///< The level it ends at: its target, or the level there is for a stage there already.
};

/// @brief A timed stage of @p length samples (1 / @p length = @p inverse) toward @p target along @p curve, entered from
/// the level @p from, @p position samples into it. A stage that @p resumes, entered from a level above 0, starts where
/// its curve from 0 reaches that level (so a retrigger is shorter); from at or past its target, it is over at once.
[[nodiscard]] inline Entry entry(bool resumes, f32 from, f32 target, f32 curve, f32 length, f32 inverse, f32 position) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	Entry e{.hi = position * inverse, .lo = 0.f, .from = from, .left = length - position, .end = target};
	if (resumes && from > 0.f) {
		if (from < target) {
			const CurvePosition at = curve_position(curve, from / target);
			e.hi = at.phase;
			e.lo = at.rest;
			e.left = ((1.f - at.phase) - at.rest) * length;
			e.from = 0.f;
		}
		else { // there already
			e.left = 0.f;
			e.end = from;
		}
	}
	return e;
}

/// @brief The level a gate-on starts from: the program's restart level, or (a negative restart) the level there is.
[[nodiscard]] inline f32 start_level(f32 restart, f32 level) {
	return restart >= 0.f ? restart : level;
}

/// @brief Whether a gate-off enters the release segment @p release: when the program has one (not negative) and the
/// envelope runs a stage (@p index not negative) that is not it, and is not fading.
[[nodiscard]] inline bool releases(f32 release, f32 index, bool fading) {
	return release >= 0.f && index >= 0.f && index != release && !fading;
}

} // namespace deluge::dsp::fp::stages
