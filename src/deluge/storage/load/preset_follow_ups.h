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
/// @brief The follow-ups the shell host installs for the preset consumers whose tail is view code: the acquirer runs
///        them when their preset arrives.

#include "storage/preset_acquisition.h"

#include <cstddef>

namespace deluge::storage::load {

/// The number of preset consumers: one past the last enumerator.
inline constexpr size_t kPresetConsumerCount =
    static_cast<size_t>(deluge::storage::PresetConsumer::KeyboardChangeType) + 1;

/// A consumer's follow-up after its preset arrived: runs synchronously, before the acquirer deletes an untaken preset.
using PresetFollowUp = void (*)(const deluge::storage::PresetRequest& request,
                                const deluge::storage::AcquireResult& acquired);

/// @brief Install @p follow_up as @p consumer's: the engine host's, at boot.
void set_follow_up(deluge::storage::PresetConsumer consumer, PresetFollowUp follow_up);

/// @brief Run @p request's consumer's installed follow-up with what was acquired.
/// @return false when none is installed.
bool run_follow_up(const deluge::storage::PresetRequest& request, const deluge::storage::AcquireResult& acquired);

} // namespace deluge::storage::load
