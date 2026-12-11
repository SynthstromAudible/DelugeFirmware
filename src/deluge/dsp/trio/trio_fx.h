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

	/// After this long with no input the trio stops rendering even if it still rings (its resonances at their
	/// longest, low and narrow, ring for seconds), and is what the owner reports as its tail.
	static constexpr int32_t kTailSamples = 2 * 44100;

	TrioFX() { kernel_.configure(44100.f); }

	/// Silences the filters and restarts the movement.
	void reset() {
		kernel_.reset();
		samplesWithoutInput_ = 0;
		asleep_ = false;
	}

	/// The kernel's settings for main's mod FX values: @p rate (frequency) and @p depth (spread) their final (patched)
	/// values, @p offset (movement) and @p feedback (resonance) the unpatched knobs.
	[[nodiscard]] static Kernel::Settings settingsFor(int32_t rate, int32_t depth, q31_t offset, q31_t feedback);

	/// One block, in place.
	void process(std::span<StereoSample> buffer, int32_t rate, int32_t depth, q31_t offset, q31_t feedback,
	             bool anySoundComingIn);

	/// @return How long the trio may still ring: 0 once it has gone quiet.
	[[nodiscard]] int32_t getSamplesToShutdown() const { return asleep_ ? 0 : kTailSamples; }

private:
	Kernel kernel_;
	int32_t samplesWithoutInput_ = 0;
	bool asleep_ = false;
};
