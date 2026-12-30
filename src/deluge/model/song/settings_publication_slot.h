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
/// @brief The settings part's publication slot, shared by its two halves (settings_publication.cpp,
/// settings_publication_render.cpp); no other file reaches it.

#include "model/song/settings_publication.h"
#include "processing/engines/render_domain.h"

import deluge.base.concurrency.publication;

namespace deluge::model {

/// The render's settings part: the published one, the staged one (a batch's or a swap's incoming), and the one a take
/// displaced, for the interaction tier to retire.
using SettingsSlot = base::concurrency::Publication<SettingsPart, AudioEngine::RenderRetire<SettingsPart>>;

/// @return The slot.
[[nodiscard]] SettingsSlot& settings_slot() noexcept;

} // namespace deluge::model
