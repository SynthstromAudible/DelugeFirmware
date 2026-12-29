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

module;

#include "plugin/memory_service.h"

/// @file
/// @brief The live histories an input oscillator owns, and the view of them its voices read.
export module deluge.instruments.classic.audio.ports:live_inputs;

import std;
import deluge.dsp.core;
import deluge.dsp.fixed.pitch_shift;
import deluge.instruments.classic.types;

export namespace deluge::instruments::classic::audio::ports {

/// @brief The bytes of one pitch shifter's block: the larger of the mono and the stereo shifter.
constexpr std::size_t kShifterBytes = std::max(sizeof(dsp::fixed::pitch_shift::LivePitchShifter<dsp::Q<31>>),
                                               sizeof(dsp::fixed::pitch_shift::LivePitchShifter<dsp::StereoSample>));
/// @brief The alignment of one pitch shifter's block: the larger of the mono and the stereo shifter's.
constexpr std::size_t kShifterAlign = std::max(alignof(dsp::fixed::pitch_shift::LivePitchShifter<dsp::Q<31>>),
                                               alignof(dsp::fixed::pitch_shift::LivePitchShifter<dsp::StereoSample>));

/// @brief The histories an input oscillator's voices read, borrowed from its @ref LiveInputStore, and the pool their
/// pitch shifters take their blocks from.
/// @details The mono history is the oscillator's channel's (left or right); a stereo oscillator has the stereo history
/// and the left one, which its shifters read when no stereo input was plugged in at their note's start. Either may be
/// absent: not an input type, or out of memory. The pool is the host's, one for every input oscillator; absent when
/// the host made none.
struct LiveInputs {
	dsp::fixed::pitch_shift::MonoLiveInput* mono = nullptr;
	dsp::fixed::pitch_shift::StereoLiveInput* stereo = nullptr;
	plugin::MemoryService* memory = nullptr; ///< where the shifters' pool is; null when not an input type
	plugin::BlockPoolId shifters{};          ///< the shifters' pool, of kShifterBytes blocks

	/// @brief The history a shifter of @p Frame reads.
	template <typename Frame>
	[[nodiscard]] dsp::fixed::pitch_shift::LiveInput<Frame>* of() const {
		if constexpr (std::is_same_v<Frame, dsp::StereoSample>) {
			return stereo;
		}
		else {
			return mono;
		}
	}
};

/// @brief The live histories an input oscillator owns.
/// @details Made on the interaction tier (@ref for_type allocates) and handed to the render by @ref swap, which the
/// owner runs inside the host's audio-excluded section; the histories it swapped out are freed with the store they
/// went to, after the section. The render only reads @ref inputs and writes the histories. Each history is freed
/// through the memory it was made from, which travels with it on a swap.
class LiveInputStore {
public:
	LiveInputStore() = default;
	~LiveInputStore();
	LiveInputStore(const LiveInputStore&) = delete;
	LiveInputStore& operator=(const LiveInputStore&) = delete;
	constexpr LiveInputStore(LiveInputStore&& other) noexcept { swap(other); }
	LiveInputStore& operator=(LiveInputStore&&) = delete;

	/// @brief The histories an oscillator of @p type reads, made afresh from @p memory, and its shifters' pool: none
	/// unless @p type is an input type. A history or pool @p memory refuses is left absent.
	/// @param memory Where the histories come from; it must outlive this store and every store it swaps with.
	[[nodiscard]] static LiveInputStore for_type(instruments::classic::types::OscType type,
	                                             plugin::MemoryService& memory);

	/// @brief Whether this holds exactly the histories @p type reads, every one present, and an input type's shifters'
	/// pool.
	[[nodiscard]] bool holds_for(instruments::classic::types::OscType type) const;

	/// @brief Exchanges histories with @p other.
	void swap(LiveInputStore& other) noexcept;

	/// @brief The histories, for the voices to read.
	[[nodiscard]] constexpr const LiveInputs& inputs() const { return inputs_; }

private:
	LiveInputs inputs_{};
	plugin::MemoryService* memory_ =
	    nullptr; ///< Where the histories came from; null in a default or moved-from store, which holds none.
};

} // namespace deluge::instruments::classic::audio::ports
