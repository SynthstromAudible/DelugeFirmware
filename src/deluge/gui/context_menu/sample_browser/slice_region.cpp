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

#include "gui/context_menu/sample_browser/slice_region.h"
#include "gui/l10n/l10n.h"
#include "gui/ui/slicer.h"

namespace deluge::gui::context_menu::sample_browser {
SliceRegion sliceRegion{};

char const* SliceRegion::getTitle() {
	using enum l10n::String;
	return l10n::get(STRING_FOR_SLICE);
}

std::span<char const*> SliceRegion::getOptions() {
	using enum l10n::String;
	static char const* options[] = {
	    l10n::get(STRING_FOR_SLICE_LOOP_ONLY),  //<
	    l10n::get(STRING_FOR_SLICE_WHOLE_FILE), //<
	};
	return {options, 2};
}

bool SliceRegion::acceptCurrentOption() {
	// A successful slice closes the browser and everything above it, this menu included. If it fails, returning false
	// closes just this menu, back to the slicer.
	return slicer.doSlice(currentOption == 0);
}
} // namespace deluge::gui::context_menu::sample_browser
