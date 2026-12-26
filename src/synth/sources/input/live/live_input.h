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

#include "synth/sources/input/input_channel.h"
#include "synth/sources/input/live/live_inputs.h" // MonoLiveInput, StereoLiveInput

import std.compat;
import deluge.dsp.core;
import deluge.dsp.fixed.pitch_shift;

namespace deluge::synth {

/// @brief The words of one frame of the input ring: the ring is interleaved stereo, left then right.
inline constexpr int32_t kInputRingFrameWords = 2;

/// @brief A block's view of the host's input ring: interleaved stereo Q31 words from @ref begin to @ref end, the
/// block's first frame at @ref read_pos, and the frame clock at that frame.
struct InputRing {
	const int32_t* begin;    ///< The ring's first word.
	const int32_t* end;      ///< One past the ring's last word.
	const int32_t* read_pos; ///< The block's first frame, in [begin, end).
	uint32_t now;            ///< The frame clock at read_pos.
};

/// @brief One input channel's live history, owned by an input oscillator and shared by its voices: written once per
/// audio block.
/// @details The first voice to read it in a block ingests the block's frames from the codec ring; the others find them
/// written. A block that does not follow the last one ingested (the oscillator's voices did not render for a while)
/// starts the history over.
/// @tparam Frame dsp::Q<31> for the left or right channel, dsp::StereoSample for both.
template <typename Frame>
class LiveInput {
public:
	using History = dsp::fixed::pitch_shift::InputHistory<Frame>;

	/// @brief The input of @p channel: LEFT or RIGHT for a mono input, STEREO for a stereo one.
	explicit LiveInput(InputChannel channel) : channel_(channel) {}

	/// @brief Writes this block's @p n frames from @p ring into the history, once per block.
	/// @param n The block's frames, at least 1.
	/// @param ring The block's view of the input ring.
	void ingest(int32_t n, const InputRing& ring);

	[[nodiscard]] const History& history() const { return history_; }
	[[nodiscard]] InputChannel channel() const { return channel_; }
	/// @brief The frame clock the last block ingested ended at.
	[[nodiscard]] uint32_t ingested_to() const { return ingested_to_; }

private:
	History history_{};
	uint32_t ingested_to_ = 0;
	InputChannel channel_;
};

extern template class LiveInput<dsp::Q<31>>;
extern template class LiveInput<dsp::StereoSample>;

} // namespace deluge::synth
