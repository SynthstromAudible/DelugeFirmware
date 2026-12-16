/*
 * Copyright © 2014-2026 Synthstrom Audible Limited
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

// The app-typed preset tables (l10n::String names), split out of lookuptables.cpp so that
// TU stays a gui-free leaf of numeric DSP tables. See util/lookuptables/preset_tables.h.

#include "util/lookuptables/preset_tables.h"
#include "gui/l10n/l10n.h"
#include "gui/l10n/strings.h"
#include "util/lookuptables/lookuptables.h"
#include <array>

const std::array<deluge::l10n::String, MAX_CHORD_TYPES> chordNames = {
    deluge::l10n::String::STRING_FOR_NONE,   deluge::l10n::String::STRING_FOR_FIFTH,
    deluge::l10n::String::STRING_FOR_SUS2,   deluge::l10n::String::STRING_FOR_MINOR,
    deluge::l10n::String::STRING_FOR_MAJOR,  deluge::l10n::String::STRING_FOR_SUS4,
    deluge::l10n::String::STRING_FOR_MINOR7, deluge::l10n::String::STRING_FOR_DOMINANT7,
    deluge::l10n::String::STRING_FOR_MAJOR7,
};
