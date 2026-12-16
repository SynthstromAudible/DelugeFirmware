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

#include "playback/recording_pass.h"

#include <atomic>
#include <cstdint>

namespace deluge::playback {
namespace {

/// The pass recording now: bumped by either tier, read by both. A change noted on one tier carries the pass it read,
/// so the counter orders nothing else and needs no stronger ordering than its own.
std::atomic<uint32_t> g_pass{0};

} // namespace

RecordingPass current_pass() noexcept {
	return RecordingPass{g_pass.load(std::memory_order_relaxed)};
}

void begin_pass() noexcept {
	g_pass.fetch_add(1, std::memory_order_relaxed);
}

} // namespace deluge::playback
