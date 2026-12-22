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

#include "gui/l10n/short_label.h"
#include "gui/l10n/strings.h"

import std;
import deluge.ui.l10n;

namespace deluge::l10n {

std::optional<std::string_view> shortForm(String id) {
	return deluge::ui::l10n::current().catalog.short_text(id);
}

std::string_view shortLabel(String id) {
	return deluge::ui::l10n::current().catalog.label(id);
}

} // namespace deluge::l10n
