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
/// @brief The serialization cases' host stand-in: setup and blocks that do nothing.
/// @details The device cases (src/deluge/bench/serialization_cases.cpp) decode through the project model, which these
/// specs do not link. They check the list's names and line count through these; the decodes themselves are specced in
/// tests/unit/deluge/bench/serialization, and the device run is where each block is timed.

#include "bench/serialization_cases.h"

#include <cstddef>

namespace deluge::bench {

// These cover the list, not the case's behaviour.

template <SettingsFile F, SettingsBackend B>
void SettingsDecodeCase<F, B>::setup(std::size_t /*n*/) {
}

template <SettingsFile F, SettingsBackend B>
void SettingsDecodeCase<F, B>::block(std::size_t /*n*/) {
}

template class SettingsDecodeCase<SettingsFile::Mappings, SettingsBackend::Tree>;
template class SettingsDecodeCase<SettingsFile::Mappings, SettingsBackend::Stream>;
template class SettingsDecodeCase<SettingsFile::Device, SettingsBackend::Tree>;
template class SettingsDecodeCase<SettingsFile::Device, SettingsBackend::Stream>;

} // namespace deluge::bench
