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

module;

#include "plugin/memory_service.h"

export module deluge.instruments.classic.audio.ports:pitch_shifter;

import std.compat;
import deluge.dsp.core;
import deluge.dsp.fixed.noise;
import deluge.dsp.fixed.pitch_shift;
import :live_inputs;

export namespace deluge::instruments::classic::audio::ports {

/// @brief A voice's live pitch shifter, mono or stereo as its input channel: one allocation, made when the voice's
/// pitch leaves the input's own.
/// @details A handle: ownership is explicit, as the pooled sources it lives in are reused rather than destroyed, so the
/// owner calls @ref destroy and nothing frees the shifter behind it.
class PitchShifter {
public:
	/// @brief [render] Makes the shifter for @p channels at @p phase_increment, in a block of @p inputs' shifters'
	/// pool.
	/// @return false if the pool had no block free, or there is no pool.
	[[nodiscard]] bool create(dsp::ChannelSelect channels, int32_t phase_increment, const LiveInputs& inputs);
	/// @brief [render] Ends the shifter, if there is one, and gives its block back to the pool it came from.
	void destroy();
	[[nodiscard]] constexpr bool exists() const { return block_ != nullptr; }
	/// @brief Whether the shifter's input is stereo, so its output is interleaved frames.
	[[nodiscard]] constexpr bool stereo() const { return stereo_; }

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
	void* block_ = nullptr;                   ///< the pool's block holding one instantiation
	plugin::MemoryService* memory_ = nullptr; ///< where block_ came from
	plugin::BlockPoolId pool_{};              ///< the pool block_ came from
	bool stereo_ = false;
};

} // namespace deluge::instruments::classic::audio::ports
