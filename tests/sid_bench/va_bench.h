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

#include "bench_common.h"

namespace sid_bench {

/// A render of the complex synth mode's oscillators: one band limited saw, maybe a square a fifth up beside it, maybe
/// the saw hard synced
struct VaJob {
	const char* name;
	bool two_oscillators;
	bool sync;
};

/// @param block_length The samples in each call, as render_sid()'s
Run render_va(const VaJob& job, float hz, int block_length = kBlock);

} // namespace sid_bench
