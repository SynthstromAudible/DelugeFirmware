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

#include "dsp/float/filter/bandpass_trio_neon.h"
#include "dsp/stereo_sample.h"

#include <algorithm>
#include <cstdint>
#include <span>

/// @brief The Trio mod FX: next's deluge.fx.trio slot kind (three resonant band-passes, spread and warbled) as one of
/// main's mod FX types. A shim: the DSP is the shared kernel (dsp/float/filter/bandpass_trio.h); this maps main's
/// mod FX params onto its four knobs and carries main's q31 buffer through it in float.
/// @details The params, as next's kind names them:
/// - frequency: mod FX rate (patched in a sound), its ±8 octaves of knob mapped to the centre band's 16 Hz – 20 kHz.
/// - spread: mod FX depth (patched in a sound), its knob 0 to full.
/// - resonance: mod FX feedback, its knob 0 to full.
/// - movement: mod FX offset, its knob 0 to full.
/// Rate and depth are the patched pair, so frequency and spread are the gold knobs' and take patch cables. Fully
/// wet: next's kind has a dry/wet, main's mod FX have none.
class TrioFX {
public:
	using Kernel = deluge::dsp::fp::BandpassTrio;

	/// The longest the trio rings on once its input stops. Its tail is as long as its lowest band takes to ring down
	/// (tailFor()), but a low, narrow band can ring for minutes: past this it fades out and stops.
	static constexpr int32_t kMaxTailSamples = 10 * 44100;
	/// The fade at a tail's end, which takes the output to zero rather than cutting it.
	static constexpr int32_t kFadeSamples = 4410;
	/// What the owner is told beyond the tail, so its render-skip deadline (fixed when the input stops, a block either
	/// way of when the trio sees it stop) falls after the fade has finished.
	static constexpr int32_t kTailMargin = 256;

	TrioFX() { kernel_.configure(44100.f); }

	/// Silences the filters and restarts the movement.
	void reset() {
		kernel_.reset();
		samplesWithoutInput_ = 0;
		asleep_ = false;
		fresh_ = true;
		tail_ = kMaxTailSamples;
		gain_ = 1.f;
	}

	/// The kernel's settings for main's mod FX values: @p rate (frequency) and @p depth (spread) their final (patched)
	/// values, @p offset (movement) and @p feedback (resonance) the unpatched knobs.
	[[nodiscard]] static Kernel::Settings settingsFor(int32_t rate, int32_t depth, q31_t offset, q31_t feedback);

	/// How long the trio rings once its input stops, at @p settings: its lowest band (at the bottom of its movement)
	/// ringing down from above full scale to about −120 dB, then the fade; at most kMaxTailSamples.
	[[nodiscard]] static int32_t tailFor(const Kernel::Settings& settings);

	/// One block, in place. A knob change glides across the whole block.
	void process(std::span<StereoSample> buffer, int32_t rate, int32_t depth, q31_t offset, q31_t feedback,
	             bool anySoundComingIn);

	/// @return How long the trio may still ring, from now: 0 once it has gone quiet. Fixed when its input stops (the
	/// owner sets its render-skip deadline from it then), and counting down from there.
	[[nodiscard]] int32_t getSamplesToShutdown() const {
		return asleep_ ? 0 : std::max(tail_ - samplesWithoutInput_, int32_t{0}) + kTailMargin;
	}

private:
	/// Silences the filters and stops rendering until input comes in.
	void sleep();

	Kernel kernel_;
	Kernel::Settings last_{};        ///< The last block's settings, which the next block glides from.
	bool fresh_ = true;              ///< No block yet since a reset: the next takes its settings at once.
	int32_t tail_ = kMaxTailSamples; ///< The tail, from the settings when input last came in.
	int32_t samplesWithoutInput_ = 0;
	float gain_ = 1.f; ///< The output's level: below 1 in (or coming back up from) a tail's fade.
	bool asleep_ = false;
};
