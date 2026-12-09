/*
 * Copyright © 2018-2023 Synthstrom Audible Limited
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

#include "definitions_cxx.hpp"
#include <cstdint>

namespace deluge::gui {

/// @brief What WaveformRenderData holds for one column.
enum class ColumnStatus : uint8_t {
	NOT_INVESTIGATED, ///< Nothing yet. Needs working out.
	INVESTIGATED,     ///< minPerCol / maxPerCol hold this column's peaks.
	BEYOND_WAVEFORM,  ///< Nothing to draw: the column is past either end of the waveform.
	/// minPerCol / maxPerCol hold an estimate carried over from before a zoom or scroll. Fine to draw while waiting
	/// on the card, but still needs working out.
	PLACEHOLDER,
};

struct WaveformRenderData {
	int64_t xScroll;
	int64_t xZoom;
	int64_t num_samples; ///< Waveform length at the last render. If it changes, the cached columns are stale.
	int32_t maxPerCol[kDisplayWidth];
	int32_t minPerCol[kDisplayWidth];
	ColumnStatus colStatus[kDisplayWidth];
};

} // namespace deluge::gui

using deluge::gui::ColumnStatus;
using deluge::gui::WaveformRenderData;
