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

#include "plugin/plugin.h"

#include <clap/plugin.h>

import deluge.serialization.value;

/// @file
/// @brief deluge.state-tree: an instrument's state as the song file's tree. It passes C++ objects, so only an
/// instrument built into the firmware serves it; a foreign plugin's clap.state bytes are kept as they are.
namespace deluge::plugin::clap {

inline constexpr const char* kStateTreeExt = "com.synthstrom.deluge.state-tree/1";

/// @brief The plugin's state tree. Main thread only.
struct DelugeStateTree {
	/// Writes the state into @p out.
	bool (*encode)(const clap_plugin_t* plugin, serialization::Value* out, const CodecContext* context);
	/// Reads the state from @p in and applies it; false (state unchanged) on a state it cannot read or hold.
	bool (*decode)(const clap_plugin_t* plugin, const serialization::Value* in, const CodecContext* context);
};

} // namespace deluge::plugin::clap
