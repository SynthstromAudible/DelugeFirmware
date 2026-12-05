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

#include "plugin/resources/seams.h"

#include <cstddef>
#include <optional>
#include <span>

/// @file
/// @brief A small WAV reader for wavetable files: what the plugin's file source reads from disk.
namespace deluge::plugin::resources {

/// @return A WAV file's channel 0 and its cycle length (a `clm ` chunk's `<!>N`, else 2048); nullopt for anything but
/// RIFF/WAVE PCM at 16, 24 or 32 bits or 32-bit float (WAVE_FORMAT_EXTENSIBLE of either too), or a file without a
/// `fmt ` and a `data` chunk, or with a chunk running past its end.
[[nodiscard]] std::optional<FileSource::Samples> read_wav(std::span<const std::byte> bytes);

} // namespace deluge::plugin::resources
