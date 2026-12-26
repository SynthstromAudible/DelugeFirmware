/*
 * Copyright © 2018-2023 Synthstrom Audible Limited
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

#include "synth/sources/input/live/live_inputs.h"

import std.compat;
import deluge.dsp.core;
import deluge.dsp.fixed.noise;
import deluge.dsp.fixed.pitch_shift;

namespace deluge::synth {

/// @brief A voice's live pitch shifter, mono or stereo as its input channel: one allocation, made when the voice's
/// pitch leaves the input's own.
/// @details A handle: ownership is explicit, as the pooled sources it lives in are reused rather than destroyed, so the
/// owner calls @ref destroy and nothing frees the shifter behind it.
class PitchShifter {
public:
	/// @brief Makes the shifter for @p channel at @p phase_increment. @return false if the allocator had no room.
	[[nodiscard]] bool create(dsp::fixed::pitch_shift::InputChannel channel, int32_t phase_increment);
	/// @brief Frees the shifter, if there is one.
	void destroy();
	[[nodiscard]] bool exists() const { return block_ != nullptr; }
	/// @brief Whether the shifter's input is stereo, so its output is interleaved frames.
	[[nodiscard]] bool stereo() const { return stereo_; }

	/// @brief Adds @p num_samples of the pitch-shifted input into @p output_buffer (interleaved when stereo), through
	/// the shifter of the input's frame.
	/// @details See dsp::fixed::pitch_shift::LivePitchShifter::render. Nothing is rendered when the oscillator has no
	/// history of the shifter's frame.
	/// @param ring The block's view of the input ring, which the history ingests from.
	/// @param inputs The oscillator's histories; the shifter reads the one of its frame.
	/// @return The hops made: the host folds them into its per-routine CPU-load accounting.
	[[nodiscard]] int32_t render(dsp::Q<31>* output_buffer, int32_t num_samples, int32_t phase_increment,
	                             dsp::Q<31> amplitude, dsp::Q<31> amplitude_increment,
	                             int32_t interpolation_buffer_size, const dsp::fixed::pitch_shift::InputRing& ring,
	                             const LiveInputs& inputs, dsp::fixed::Cong& noise);
	[[nodiscard]] bool may_be_removed_without_click() const;

private:
	void* block_ = nullptr; ///< The allocator's block holding one instantiation.
	bool stereo_ = false;
};

} // namespace deluge::synth
