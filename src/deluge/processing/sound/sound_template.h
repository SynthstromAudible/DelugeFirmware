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

#include "definitions_cxx.hpp"
#include <array>
#include <cstdint>

class ModelStackWithThreeMainThings;
class PatchCable;
class PatchCableSet;
class PatchingReservation;

namespace deluge {

/// A one-step setup of a sound for a style of playing (see Sound::applyTemplate). Applying one doesn't depend on how
/// the sound was set up before, and nothing records which was applied.
enum class SoundTemplate : uint8_t {
	ADSR,   ///< Envelopes 1 and 2 ADSR
	DRUM,   ///< Envelopes 1 and 2 AHD: one-shot hits
	MPE,    ///< Envelope 1 follows pressure, envelope 2 follows Y
	SAMPLE, ///< What a new kit row gets: sample oscillators, AR envelopes, no filters
	DX7,    ///< What a new DX7 synth gets: the DX7 engine on oscillator 1
};

/// What a new synth starts as: its synth mode, and whether it's the DX7 engine (in SynthMode::SUBTRACTIVE)
struct SynthType {
	SynthMode mode = SynthMode::SUBTRACTIVE;
	bool is_dx = false;
};

struct CableDefault {
	PatchSource source;
	int32_t param;
	int8_t userAmount;
};

/// The expression cables a new sound gets: pressure to volume, and Y to the brightness control for the synth mode
std::array<CableDefault, 2> defaultExpressionCables(SynthMode synthMode);

/// Whether the MPE template drops the cable. Its envelopes carry the expression, so it drops cables which would apply
/// it a second time: pressure to volume (envelope 1 is the volume envelope), Y to anything envelope 2 is patched to,
/// and cables adjusting those cables' depth.
bool mpeTemplateDropsCable(const PatchCable& cable, PatchCableSet& cables);

/// Whether applying the template to a sound in synthMode fits, reserving the patching it rebuilds: the edited clip's,
/// only where the template changes its cables, and with Track Link every clip's it adds routes to.
/// TOO_MANY_PATCH_CABLES without the cable slots its routes need, and INSUFFICIENT_RAM without the memory.
Error soundTemplateFits(SoundTemplate soundTemplate, SynthMode synthMode,
                        ModelStackWithThreeMainThings const* modelStack, PatchingReservation& reservation);

} // namespace deluge
