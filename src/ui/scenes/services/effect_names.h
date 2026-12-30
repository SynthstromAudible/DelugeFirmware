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

/// @file
/// @brief The effects' display names, keyed by their neutral words, as ids: callers read them through the locale in
///        use.

#include "effects/words.h"

import deluge.ui.l10n.id;
import std.compat;

namespace deluge::ui::scenes::services {

/// @brief The id of the mod-FX type @p type's display name.
/// @param type The mod-FX type.
/// @return Its name's id; "Disabled"'s for None.
[[nodiscard]] l10n::TextId mod_fx_name(effects::ModFxType type);

/// @brief The id of the display name of the mod-FX param @p param under type @p type, whose meaning the type changes
///        (a grain's "offset" is its own word).
/// @param type       The mod-FX type.
/// @param param      The param to name.
/// @param short_name Whether to give the short form the knob popups and column labels use.
/// @return Its name's id; "None"'s for a value no param has.
[[nodiscard]] l10n::TextId mod_fx_param_name(effects::ModFxType type, effects::ModFxParam param, bool short_name);

/// @brief The id of the name of the filter parameter a mode's morph knob sets, which the mode's family decides.
/// @param family     The filter mode's family.
/// @param short_name Whether to give the short form the column labels use (only the SVF family has one).
/// @return "Drive"'s for the low-pass ladders, "FM"'s for the high-pass ladder, "Morph"'s for the SVF modes and
///         "None"'s for a filter that is off.
[[nodiscard]] l10n::TextId filter_morph_name(effects::FilterFamily family, bool short_name);

/// @brief The id of the name of reverb preset @p preset, as the knobs' popups show it.
/// @param preset The preset's index into effects::kReverbPresets; it wraps modulo the number of presets.
/// @return "Small room"'s, "Medium room"'s or "Large room"'s.
[[nodiscard]] l10n::TextId reverb_preset_name(size_t preset);

} // namespace deluge::ui::scenes::services
