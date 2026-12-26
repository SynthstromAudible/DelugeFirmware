/*
 * Copyright © 2020-2023 Synthstrom Audible Limited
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

#include "hid/encoders.h"
#include "board_config.h" // PLACE_SDRAM_BSS
#include "libdeluge/encoder_io.h"
import std.compat;
#include <libdeluge/scheduler.h>

namespace deluge::hid::encoders {

static_assert(ContinuousEncoder::kMaxRuns == DELUGE_ENCODER_EDGE_RUNS);

// ── DetentedEncoder ────────────────────────────────────────────────────────

// -- ContinuousEncoder ------------------------------------------------------

void ContinuousEncoder::applyEdges(int8_t edges) {
	applyEdges(edges, getSystemTime());
}

// ── Named encoder globals ──────────────────────────────────────────────────

// Read and written on the interaction tier only, so in SDRAM.
PLACE_SDRAM_BSS DetentedEncoder scrollY;
PLACE_SDRAM_BSS DetentedEncoder scrollX;
PLACE_SDRAM_BSS DetentedEncoder tempo;
PLACE_SDRAM_BSS DetentedEncoder select;
PLACE_SDRAM_BSS ContinuousEncoder mod0;
PLACE_SDRAM_BSS ContinuousEncoder mod1;

DetentedEncoder& functionEncoderAt(size_t i) {
	static DetentedEncoder* const table[] = {&scrollY, &scrollX, &tempo, &select};
	return *table[i];
}

ContinuousEncoder& modEncoderAt(size_t i) {
	static ContinuousEncoder* const table[] = {&mod0, &mod1};
	return *table[i];
}

} // namespace deluge::hid::encoders
