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

/// @file
/// @brief DELUGE_VECTORIZE_FLOAT_LOOP: lets Clang put the float loop after it on ARMv7 NEON.
/// @details On ARMv7 Clang's loop vectorizer treats float vectorization as unsafe (NEON flushes denormals) and takes
/// a float loop only when every operation carries all the fast-math flags, which the build does not set;
/// `#pragma clang loop vectorize(enable)` is the loop saying it accepts NEON's flush-to-zero lanes. On a reduction (a
/// sum, a dot product) it also lets Clang reorder the additions into lanes, so the result rounds differently from the
/// written order: mark a reduction only where that order does not matter. The macro is that pragma on an ARMv7 build
/// whose optimisation level runs the loop vectorizer and nothing elsewhere: a host build, an unoptimised one, or one at
/// -Og or -O1 (clang's -O1 pipeline has no loop vectorizer, though it defines __OPTIMIZE__; the build defines
/// DELUGE_NO_LOOP_VECTORIZER for those) may not vectorize the loop at all, and there the request would fail as an
/// error (-Wpass-failed under -Werror). scripts/check_float_autovec.py finds the float loops that need it.

#if defined(__clang__) && defined(__ARM_NEON) && !defined(__aarch64__) && defined(__OPTIMIZE__)                        \
    && !defined(DELUGE_NO_LOOP_VECTORIZER)
#define DELUGE_VECTORIZE_FLOAT_LOOP _Pragma("clang loop vectorize(enable)")
#else
#define DELUGE_VECTORIZE_FLOAT_LOOP
#endif
