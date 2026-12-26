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

export module deluge.dsp.fixed.pitch_shift:live_shifter;

import std.compat;
import deluge.dsp.core;
import deluge.dsp.drivers;
import deluge.dsp.fixed.noise;
import :hop_scheduler;
import :input_history;
import :live_input;
import :play_head;

export namespace deluge::dsp::fixed::pitch_shift {

/// @brief One voice's live pitch shifter over a mono (@p Frame dsp::Q<31>) or stereo (dsp::StereoSample) input.
/// @details Two play heads over the channel's live history, cross-faded at each hop: the @ref
/// HopScheduler cuts each block into segments at its hops and gives each head's amplitude
/// across a segment, and each head renders the segment in place as a @ref PlayHead kernel.
template <typename Frame>
class LivePitchShifter {
public:
	using Kernel = PlayHead<Frame>;
	using History = InputHistory<Frame>;

	/// @brief A shifter starting at @p phase_increment.
	explicit LivePitchShifter(int32_t phase_increment);

	/// @brief Adds @p num_samples of the pitch-shifted input into @p output_buffer (interleaved when stereo).
	/// @details The history is ingested first, once per block whichever voice reads it. Without a history, nothing is
	/// rendered.
	/// @param ring The block's view of the input ring, which the history ingests from.
	/// @param input The history the shifter reads, or null when the oscillator has none of this frame.
	/// @return The hops made: the host folds them into its per-routine CPU-load accounting.
	[[nodiscard]] int32_t render(dsp::Q<31>* output_buffer, int32_t num_samples, int32_t phase_increment,
	                             dsp::Q<31> amplitude, dsp::Q<31> amplitude_increment,
	                             int32_t interpolation_buffer_size, const InputRing& ring, LiveInput<Frame>* input,
	                             dsp::fixed::Cong& noise);

	/// @brief Whether the shifter can go without a click: no crossfade running and the newer head reading direct.
	[[nodiscard]] constexpr bool may_be_removed_without_click() const {
		return !scheduler_.crossfading() && heads_.newer.state().kind == HeadKind::DIRECT;
	}

private:
	using Scheduler = HopScheduler<Frame>;

	[[nodiscard]] static std::span<Frame> frames_of(dsp::Q<31>* output_buffer, int32_t num_samples);
	void configure(dsp::Mono<Kernel>& head, const History& history, int32_t phase_increment, int32_t which_kernel,
	               int32_t interpolation_buffer_size);

	Scheduler scheduler_;
	PlayHeads<Frame> heads_{};
	bool placed_ = false; ///< The newer head has been placed at the input's first block.
};

} // namespace deluge::dsp::fixed::pitch_shift
