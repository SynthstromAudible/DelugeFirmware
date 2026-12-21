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
 *
 * Heavily based on Mutable Instruments' code, copyright 2013 Emilie Gillet (MIT License):
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy of this software and associated
 * documentation files (the "Software"), to deal in the Software without restriction, including without limitation
 * the rights to use, copy, modify, merge, publish, distribute, sublicense, and/or sell copies of the Software, and to
 * permit persons to whom the Software is furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in all copies or substantial portions of
 * the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO
 * THE WARRANTIES OF MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
 * AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT,
 * TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
 * SOFTWARE.
 */

#pragma once

#include "dsp/fixed/envelope/expo_decay.h"
#include "dsp/fixed/envelope/strike.h"
#include "dsp/fixed/filter/chamberlin_svf.h"
#include "dsp/fixed/filter/leaky_integrator.h"
#include "dsp/fixed/osc/square_cluster.h"

import std.compat;
import deluge.dsp.core;

/// @file
/// @brief MI's voicing: its four drums' knobs turned into the drum kernels' physical settings.
/// @details Each mapping copies MI's setter arithmetic on its 16-bit knob words, then converts the result to
/// seconds, Hz and levels. MI's code ran at 48 kHz, so its sample counts and per-sample ratios are converted at 48 kHz;
/// the sample rate given here enters only the kernels' `coefficients()`. Every kernel is set to truncate to MI's
/// 16-bit word (truncate_bits 12), which is part of how MI's drums decay; clear it for the precise kernels.
namespace deluge::bench::analog_drum {

using dsp::f32;
using dsp::Q;
using dsp::fixed::ChamberlinSvf;
using dsp::fixed::ExpoDecay;
using dsp::fixed::LeakyIntegrator;
using dsp::fixed::SquareCluster;
using dsp::fixed::Strike;

/// @brief A MIDI note (fractional) in Hz: 440 · 2^((note − 69)/12).
[[nodiscard]] f32 note_hz(f32 note);

/// @brief The FM drum's envelope time for MI's 16-bit decay word: MI's lut_env_increments (0.5 ms to 8 s on an
/// x^-(1/0.175) curve), interpolated as its ComputeEnvelopeIncrement does, as seconds at 48 kHz.
[[nodiscard]] f32 env_time_s(uint16_t decay);

/// @brief The bass drum's kernels' settings.
/// @details Assembled as MI's code does: the excitation is pulse_up + pulse_down + pedestal_gate (whose pedestal covers
/// pulse_down's wait and its firing sample); the resonator (BAND) takes it, and runs at resonator_attack's cutoff
/// while attack_gate is pending (the 4 ms after the trigger); excitation/16 plus the resonator feeds the tone filter.
struct BassDrumSettings {
	Strike::Settings pulse_up{};                   ///< The 8.4× pulse on the trigger.
	Strike::Settings pulse_down{};                 ///< The negative pulse 1 ms later.
	Strike::Settings pedestal_gate{};              ///< Level 0: its pedestal, 0.5, until pulse_down has fired.
	Strike::Settings attack_gate{};                ///< Level 0: pending for the attack's 4 ms.
	ChamberlinSvf<1>::Settings resonator{};        ///< The body, BAND, with punch.
	ChamberlinSvf<1>::Settings resonator_attack{}; ///< The body 17 semitones up, for the attack.
	LeakyIntegrator::Settings tone{};              ///< The tone filter.
	Q<27> up_level{};                              ///< pulse_up's level: 12 · 0.7.
	Q<27> down_level{};                            ///< pulse_down's level: −19662/32768 · 0.7.
	Q<27> attack_level{};                          ///< attack_gate's level: 0 (only its gate is read).
};

/// @brief The bass drum from MI's four knobs (frequency, punch, tone, decay), or two in half mode (tone, decay).
[[nodiscard]] BassDrumSettings bass_drum(std::array<uint16_t, 4> knobs, bool half_mode, f32 sample_rate);

/// @brief The snare's kernels' settings.
/// @details body1 (BAND) takes ex1_up + ex1_down (+ ex1_down's pedestal); body2 (BAND) takes ex2 (+ its pedestal);
/// each body's output adds its excitation/16. noise (BAND) filters the owner's noise, times noise_env. The drum is
/// body1 × gain1 + body2 × gain2 + noise × noise_env.
struct SnareDrumSettings {
	Strike::Settings ex1_up{};          ///< Body 1's pulse.
	Strike::Settings ex1_down{};        ///< Body 1's negative pulse 1 ms later, with its pedestal.
	Strike::Settings ex2{};             ///< Body 2's pulse 1 ms later, with its pedestal.
	Strike::Settings noise_env{};       ///< The snappy envelope.
	ChamberlinSvf<1>::Settings body1{}; ///< The lower body.
	ChamberlinSvf<1>::Settings body2{}; ///< The upper body, an octave up.
	ChamberlinSvf<1>::Settings noise{}; ///< The noise band, four octaves up.
	Q<27> ex1_up_level{};               ///< 15.
	Q<27> ex1_down_level{};             ///< −1.
	Q<27> ex2_level{};                  ///< 0.4.
	Q<27> noise_level{};                ///< The snappy amount.
	Q<27> gain1{};                      ///< Body 1's gain, up to 0.67.
	Q<27> gain2{};                      ///< Body 2's gain, up to 1.17.
};

/// @brief The snare from MI's four knobs (frequency, tone, snappy, decay), or two in half mode (tone, snappy).
[[nodiscard]] SnareDrumSettings snare_drum(std::array<uint16_t, 4> knobs, bool half_mode, f32 sample_rate);

/// @brief MI's six hat squares, Hz, in its phase order: its 48 kHz increments, which truncate these.
inline constexpr std::array<f32, 6> kHatHz{540.F, 800.F, 414.F, 607.F, 740.F, 1050.F};

/// @brief The hat's kernels' settings.
/// @details metal → noise (BAND, two passes) → Clip UNIPOLAR at full scale → × vca → Clip BIPOLAR → coloration (HIGH,
/// two passes) → × 2 → Clip BIPOLAR.
struct HatSettings {
	SquareCluster<6>::Settings metal{};      ///< The six squares.
	ChamberlinSvf<2>::Settings noise{};      ///< The band, about 3.5 kHz a pass.
	ChamberlinSvf<2>::Settings coloration{}; ///< The high-pass, about 4.7 kHz a pass.
	Strike::Settings vca{};                  ///< The VCA's envelope.
	Q<27> vca_level{};                       ///< Its level, MI's 15 × (1/16) × 2: 15/8.
};

/// @brief The hat. The MI original gives it no knobs.
[[nodiscard]] HatSettings hat(f32 sample_rate);

/// @brief The FM drum's settings: everything the 4-sample loop above the kernels reads.
/// @details Pitch, in semitones, is base_note + fm_env · fm_amount + aux_env · aux_strength + 4 · the previous
/// output (MI's previous_sample ≫ 6, in 1/128 semitone), held below note 128.
struct FmDrumSettings {
	f32 base_note = 0.F;       ///< Semitones.
	f32 fm_amount = 0.F;       ///< Semitones at the FM envelope's top.
	f32 aux_strength = 0.F;    ///< Semitones at the aux envelope's top.
	ExpoDecay::Settings am{};  ///< The amplitude envelope.
	ExpoDecay::Settings fm{};  ///< The pitch envelope.
	ExpoDecay::Settings aux{}; ///< The 20 ms click envelope.
	Q<31> noise{};             ///< The noise blend.
	Q<31> overdrive{};         ///< The overdrive blend.
	uint32_t start_phase = 0;  ///< The sine's phase on a trigger.
};

/// @brief The FM drum from MI's four knobs (frequency, FM amount, decay, noise), or, in half mode, two knobs morphed
/// through MI's bass drum map (or its snare map with @p sd_range).
[[nodiscard]] FmDrumSettings fm_drum(std::array<uint16_t, 4> knobs, bool half_mode, bool sd_range, f32 sample_rate);

/// @brief MI's FM drum morph: the four knobs at (@p x, @p y) on its bass drum or snare map, by its integer bilinear
/// interpolation.
[[nodiscard]] std::array<uint16_t, 4> morph(uint16_t x, uint16_t y, bool sd_range);

} // namespace deluge::bench::analog_drum
