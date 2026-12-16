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

/// @file
/// @brief The numeric `Error` mapping for the loader verdict libdeluge/audio_load.h carries.
///
/// Not part of the C ABI: audio_load.h is the contract everything crossing the boundary keeps. This
/// header exists only so the one numeric `Error` mapping that boundary defines has a single
/// definition, rather than a second copy in whichever translation unit collects a result.
#pragma once

#include "base/error.h"
#include "definitions_cxx.hpp" // Error
#include <cstdint>

namespace deluge::storage {

/// @brief Map a Deluge `Error` code as it crosses libdeluge/audio_load.h (a `uint8_t`) back to
///        `Error`, by number.
///
/// Matched by number rather than `static_cast<Error>(byte)`, so a byte no enumerator names becomes
/// `Error::UNSPECIFIED` instead of a value no switch handles. The numeric identity this depends on is
/// pinned by static_asserts in sample_build.cpp, so an `Error` enumerator inserted in base/error.h
/// breaks the build rather than silently shifting every later code.
///
/// @param v A byte received through audio_load.h (`DelugeAudioLoadResult::error`).
/// @return The matching `Error`; `Error::UNSPECIFIED` for a byte that is not one of `Error`'s values
///         (a fail-safe degrade, matching the direction the ABI's other byte mappings take).
Error errorFromAbiByte(uint8_t v) noexcept;

} // namespace deluge::storage
