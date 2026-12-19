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
#include "modulation/patch/polarity.h"
#include <array>
#include <cstdint>
#include <span>

class ModelStackWithThreeMainThings;
class PatchCable;
class PatchCableSet;
class PatchingReservation;

namespace deluge {

/// A one-step setup of a sound for a style of playing (see Sound::applyTemplate). Applying one doesn't depend on how
/// the sound was set up before, and nothing records which was applied. Each synth mode lists those that suit it
/// (templatesFor()).
enum class SoundTemplate : uint8_t {
	ADSR,   ///< Envelopes 1 and 2 ADSR
	DRUM,   ///< Envelopes 1 and 2 AHD: one-shot hits
	MPE,    ///< Envelope 1 follows pressure, envelope 2 follows Y
	SAMPLE, ///< What a new kit row gets: sample oscillators, AR envelopes, no filters
	DX7,    ///< What a new DX7 synth gets: the DX7 engine on oscillator 1

	// The SID mode's: each sets up the whole voice, as a C64 tune would play it (Sound::applySidTemplate())
	SID_CHIP, ///< A plain chip voice: a 25% pulse, an organ envelope, no filter. What choosing the SID mode applies
	SID_ARP,  ///< A chord played as one voice: the arpeggiator at 50 notes a second
	SID_BASS, ///< A bass jumping octaves: the arpeggiator over two octaves in 16ths
	SID_LEAD, ///< A lead with vibrato and slides between notes
	SID_PWM,  ///< The pulse width swept by an LFO
	SID_SYNC, ///< Hard sync, the synced oscillator's pitch swept down by envelope 2
	SID_RING, ///< A ring modulated bell
	SID_DRUM, ///< Noise over a falling triangle, one-shot: the SID mode's Drum
	LAST = SID_DRUM,
};

/// Whether @p soundTemplate is one of the SID mode's
constexpr bool isSidTemplate(SoundTemplate soundTemplate) {
	return soundTemplate >= SoundTemplate::SID_CHIP;
}

/// The templates the Template menu offers a sound in @p synthMode, in its order. The first is where the menu starts.
std::span<const SoundTemplate> templatesFor(SynthMode synthMode);

struct CableDefault {
	PatchSource source;
	int32_t param;
	int8_t userAmount;
};

/// A route a SID template adds, at a strength as the route menu shows it, in hundredths (its 50.00 is 5000), and with
/// its polarity: whatever the polarity new routes default to, an envelope's must be unipolar, or the note would sit out
/// of tune once the envelope falls
struct SidTemplateRoute {
	PatchSource source;
	int32_t param;
	int32_t hundredths;
	Polarity polarity;
};

/// The routes @p soundTemplate (a SID one) adds on top of a new synth's
std::span<const SidTemplateRoute> sidTemplateRoutes(SoundTemplate soundTemplate);

/// The expression cables a new sound gets: pressure to volume, and Y to the brightness control for the synth mode (the
/// pulse width in the SID mode, whose templates leave the filter off)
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
