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

#include "gui/ui/sound_editor.h"
#include "processing/sound/sound.h"
#include "processing/sound/synth_mode_traits.h"

namespace deluge::gui::menu_item {

/// Whether the sound being edited is in a mode with paired-source warpers (SynthMode::VIRTUAL_ANALOG, PHYSICAL). There
/// some oscillator and modulator params are the engine's timbre, colour and shape, and their menus take those names
/// (see voice_virtual_analog.cpp and voice_physical.cpp for the mappings)
inline bool editingPairedSound() {
	return soundEditor.currentSound != nullptr && synth_mode::hasPairedSources(soundEditor.currentSound->synthMode);
}

/// Whether the sound being edited is in SynthMode::PHYSICAL: its oscillators are exciters, its warpers resonators
inline bool editingPhysicalSound() {
	return soundEditor.currentSound != nullptr && synth_mode::usesPhysicalModels(soundEditor.currentSound->synthMode);
}

} // namespace deluge::gui::menu_item
