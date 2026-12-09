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

// fixed::fft::RealFft built with unsafe-math float flags (-O2 -funsafe-math-optimizations, set in CMake), against
// the transforms recorded under the same flags.
#define REAL_FFT_UNSAFE_MATH 1
#include "real_fft_body.h" // NOLINT(bugprone-suspicious-include)

#include "support/spec_main.h"

DELUGE_SPEC(real_fft_unsafe_math_spec, real_fft)
