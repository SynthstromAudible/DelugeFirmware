/*
 * Copyright © 2016-2023 Synthstrom Audible Limited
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

#include "modulation/patch/patch_cable.h"
#include "definitions_cxx.hpp"
#include "instruments/classic/cables.h"

#include <storage/flash_storage.h>
#include <string_view>

std::string_view polarityToString(const Polarity polarity) {
	return deluge::instruments::classic::to_string(polarity);
}

Polarity PatchCable::getDefaultPolarity(PatchSource source) {
	return deluge::instruments::classic::fixed_polarity(source).value_or(FlashStorage::defaultPatchCablePolarity);
}

void PatchCable::setDefaultPolarity() {
	polarity = getDefaultPolarity(from);
}
