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
// A row's params box is made on the interaction tier, so this runs from SDRAM (sdram_sources.txt); its retire runs
// from SRAM (row_publication_render.cpp).

#include "model/note/row_params.h"
#include "memory/heaps.h"
#include "util/exceptions.h"

import std;

namespace deluge::model {

RowParamsHandle::RowParamsHandle() {
	void* memory = memory::alloc_sdram(sizeof(RowParams), alignof(RowParams));
	if (memory == nullptr) {
		throw exception::BAD_ALLOC;
	}
	box_ = new (memory) RowParams();
}

} // namespace deluge::model
