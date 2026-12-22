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

#include "dsp/fp/envelope/envelope.h"
#include "dsp/fp/filter/chamberlin_svf.h"
#include "dsp/fp/physical/bore.h"
#include "dsp/fp/physical/feedback_comb.h"
#include "dsp/fp/physical/saturating_loop.h"
import std.compat;
import deluge.dsp.core;

/// @file
/// @brief The layered-drum voicing: the layered drum's knobs turned into its kernels' physical settings, once per
/// block, in scalar code.
/// @details Every curve is a closed form. Knobs are in [0, 1] (a byte / 255); the rate is an argument, and every
/// constant given at 48 kHz (the resonator's) is converted from it, so the kernels keep their times at any rate. All of
/// it is libm-free (fp/math/coefficients.h), so every target computes the same settings.
namespace deluge::bench::layered_drum {

using dsp::f32;
using dsp::fp::Bore;
using dsp::fp::ChamberlinSvf;
using dsp::fp::Envelope;
using dsp::fp::FeedbackComb;
using dsp::fp::SaturatingLoop;

/// @brief The layered drum's 0 → 1 curve c(x) = (e^{8x} − 1)/(e^8 − 1): dB-linear over about 70 dB above its foot,
/// exactly 0 at 0 and 1 at 1, monotone. @p x is clamped to [0, 1]; NaN takes 0.
[[nodiscard]] f32 layered_drum_curve(f32 x);

/// @brief A resonator's settings from the layered drum's knobs, and the gains the layer above applies around it.
/// @details The string is `send` × comb_input_gain → FeedbackComb → × loop_feed_gain → SaturatingLoop; the tube is
/// `send` → Bore (its 0.708 input gain is inside the kernel). Diffuse and direct are the output stage's gains for the
/// resonator (the layer above's).
struct LayeredDrumResonatorVoicing {
	FeedbackComb<>::Settings comb{};     ///< The string's input comb.
	f32 comb_input_gain = 0.f;           ///< The send's gain into the comb (−3 dB).
	f32 loop_feed_gain = 0.f;            ///< The comb's gain into the loop (1.2).
	SaturatingLoop<>::Settings string{}; ///< The string's loop.
	Bore<>::Settings tube{};             ///< The tube.
	f32 diffuse = 0.f;                   ///< The output stage's diffused gain.
	f32 direct = 0.f;                    ///< The output stage's direct gain.
};

/// @brief The string (TYPE 1) from DECAY @p decay, BODY @p body and TUNE @p tune at rate @p fs (Hz).
/// @details λ = c(1 − decay²); D = (24 + 2376·(1 − t′))·fs/48000, t′ = (tune·255 − 24)/231 held to [0, 1] (TUNE below
/// 24, kept for tempo sync, holds the longest period); loop gain 0.998·(1 − λ); tap gain −(0.25 + 0.5B); comb
/// delay (0.2 + 0.8·clamp(B − (1 − t′)/2, 0, 1))·192·fs/48000, feedback 0.4 + 0.45B; glides 7680 (period) and 480
/// (comb, tap gain) samples at 48 kHz. Line lengths are the least each kernel needs at @p fs (the longest delay plus a
/// guard), not a line's length: the owner allocates a power-of-two line at least that long (fp::delay::Line) and may
/// pass either value as the kernel's `line_length`.
[[nodiscard]] LayeredDrumResonatorVoicing layered_drum_string_voicing(f32 decay, f32 body, f32 tune, f32 fs);

/// @brief The tube (TYPE 0) from DECAY @p decay, BODY @p body and TUNE @p tune at rate @p fs (Hz).
/// @details reflection 1 − λ; D as the string's; the driven end's 0.767 at 48 kHz as a pole at @p fs; the junction's
/// g = e^{−(1 − r)·343/(2r)/fs}, r = 0.001 + 0.02(1 − B); the far end's double pole p = e^{−ω/fs},
/// ω = 343·(2.1393/(0.01 + 0.49(1 − B)) − 0.5), and its gain −0.9577·(ω/fs)²·p (the impulse-invariant critically
/// damped low-pass, scaled by 4.157e-10·48000²); diffuse 0.5 + 0.4125B, direct 1 − 0.292B.
[[nodiscard]] LayeredDrumResonatorVoicing layered_drum_tube_voicing(f32 decay, f32 body, f32 tune, f32 fs);

// The layer. Its constants are given at 24 kHz; every length and pole is converted through seconds, so the layer
// keeps its times at any rate.

/// @brief PITCH → Hz: 20 + 4480·p².
[[nodiscard]] f32 layered_drum_pitch_hz(f32 pitch);

/// @brief MOD AMOUNT (signed, a byte/100, [−1.27, 1.27]) → TzfmOscillator's depth at @p fs: A³·12000 Hz of
/// deviation per unit m (A³/2 cycles per sample at 24 kHz), as f/fs.
[[nodiscard]] f32 layered_drum_depth(f32 mod_amount_signed, f32 fs);

/// @brief The exp-decay modulator as an fp::Envelope program at @p fs: from 1 (restart 1) one segment of T samples
/// along c(1 − t/T) (the exponential of time constant T/8 aimed at −e⁻⁸/(1 − e⁻⁸), a curve of 8/ln 2 octaves),
/// landing on exactly 0 at T and holding it. T = 2³¹/(c(rate)·67086496 + 22369) ticks at 24 kHz: 4 s at MOD RATE 0, 1.3
/// ms at 1. Gate it with gate_on or gate_on_at.
[[nodiscard]] Envelope::Settings layered_drum_sweep(f32 mod_rate, f32 fs);

/// @brief The sweep's smoothing: the fp::OnePole cutoff (fc/fs) whose pole is 0.4346 at 24 kHz.
[[nodiscard]] f32 layered_drum_sweep_smoothing(f32 fs);

/// @brief The sine modulator's frequency in Hz: (c(rate)·268430976 + 4474)·24000/2³², 0.025 Hz … 1.5 kHz.
[[nodiscard]] f32 layered_drum_mod_sine_hz(f32 mod_rate);

/// @brief The random modulator's rate (fp::RandomSlope's cycles per sample) at @p fs: the sine's frequency, over fs.
[[nodiscard]] f32 layered_drum_random_rate(f32 mod_rate, f32 fs);

/// @brief The amp EG's attack shape.
enum class LayeredDrumEg : uint8_t {
	AD,         ///< 1 − c(1 − x): a fast concave rise.
	EXP,        ///< c(x): a slow exponential rise.
	MULTI_PEAK, ///< c(0.9 + 0.1·frac(1.8·(1 − x))): from about 0.86 down to 0.45, up to 1 and down again, then 1.
};

/// @brief The amp EG as an fp::Envelope program at @p fs: the attack shape @p eg over 2³¹/(c((1 − a)²)·268345984 +
/// 89478) ticks at 24 kHz (0.33 ms … 1 s), then at once the release c(|x|), a dB-linear fall to exactly 0, over
/// 2³¹/(c((1 − r)²)·67086496 + 22369)/(1 − 31v/64) ticks (1.3 ms … 4 s, longer with velocity @p velocity in [0, 1]).
/// It restarts from 0 (AD, EXP) or c(0.98) (MULTI_PEAK) on every gate; the amp
/// smoothing (@ref layered_drum_amp_smoothing) rounds the jump.
[[nodiscard]] Envelope::Settings layered_drum_amp_eg(LayeredDrumEg eg, f32 attack, f32 release, f32 velocity, f32 fs);

/// @brief The amp's smoothing: the fp::OnePole cutoff (fc/fs) whose pole is 0.94925 at 24 kHz (τ ≈ 0.8 ms).
[[nodiscard]] f32 layered_drum_amp_smoothing(f32 fs);

/// @brief The amp's level: LEVEL/520.4 (LEVEL the byte), times 1 + 0.05·v (v the velocity byte, 0 … 31).
[[nodiscard]] f32 layered_drum_level(f32 level, f32 velocity);

/// @brief A noise SOURCE's filter at @p fs (2 HP, 3 LP, 4 BP; others LP): its mode and input gains (HP 0.473→0.265,
/// LP 0.487→0.414, BP 0.490→0.343), damping 0.5, and the coefficient map's corners, 20 Hz and 4.8 kHz, as
/// f = 2·sin(π·fc/fs) (exactly 0.005236 and 1.17033 + 0.005236 at 24 kHz).
[[nodiscard]] ChamberlinSvf::Settings layered_drum_noise_filter(int source, f32 fs);

/// @brief FOLD → fp::Folder PARABOLIC's amount: FOLD/510, [0, 0.5].
[[nodiscard]] f32 layered_drum_fold(f32 fold);

/// @brief BIT → fp::BitCrush's levels: whole numbers, 2²⁴ − 1 at 0, then ⌊6.6·((1 − b)/b)^p⌋ with p = 1 + 0.28·(1 − b):
/// 6 at the middle, down to 1 by about 0.8.
[[nodiscard]] f32 layered_drum_bit_levels(f32 bit);

/// @brief DRIVE → fp::ClipDrive's drive: d itself.
[[nodiscard]] f32 layered_drum_drive(f32 drive);

} // namespace deluge::bench::layered_drum
