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

#include "dsp/core/fixed_point.h"
#include "dsp/core/stereo_sample.h"
#include "dsp/fixed/delay/delay_processor.h"
#include "dsp/fixed/delay/delay_tape.h"
#include "effects/delay_arena.h"
#include "effects/param_fragment.h"
#include "effects/params.h"
#include "effects/state.h"
#include "effects/words.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>

namespace deluge::effects {

/// @brief A tape's shape for a delay at a rate: its played size, its storage in frames, and whether the size was
/// clamped to the tape's range.
struct TapeShape {
	std::size_t size;   ///< the played size, in frames
	std::size_t frames; ///< the storage, in frames: the size, plus the write lag when asked for
	bool clamped;       ///< the ideal size lay outside [kMinSize, kMaxSize]
};

/// @brief The tape's shape for a delay at @p rate: its ideal size, and the write lag's frames more when
/// @p include_extra_space, for the resampled write's run-off.
/// @param rate The delay's rate; 16777216 is the neutral rate.
/// @param include_extra_space Whether to add the write lag's frames to the storage.
/// @return The tape's shape.
[[nodiscard]] TapeShape tape_shape(uint32_t rate, bool include_extra_space = true);

/// @brief The tape over @p storage (shape.frames frames) for a delay at @p rate, its native rate made precise when
/// its size was clamped.
/// @param storage The tape's storage.
/// @param shape The shape tape_shape returned for @p rate.
/// @param rate The delay's rate; 16777216 is the neutral rate.
/// @return The tape.
[[nodiscard]] dsp::fixed::DelayTape make_tape(std::span<dsp::StereoSample> storage, TapeShape shape, uint32_t rate);

/// @brief A type change's tape memory: the arena's change, made before the owner's audio-excluded section.
struct DelayChange {
	ArenaChange arena;
};

/// @brief The rate a delay plays at: as given unless @p settings sync it, then scaled by @p tick_inverse to the sync
/// level and type.
/// @param rate The rate as set; 1.0 is the neutral rate.
/// @param settings The delay's settings.
/// @param tick_inverse The playback handler's time-per-internal-tick inverse.
/// @return The rate the delay plays at.
[[nodiscard]] dsp::Q<24> synced_delay_rate(dsp::Q<24> rate, const DelayState& settings, uint32_t tick_inverse);

/// @brief An owner's delay: the DSP library delay processor over a primary tape and, while the rate settles at a new
/// size, a secondary tape that grows until it is swapped in; the tapes come from the arena and go back to it.
///
/// The render starts the delay when its feedback can sound and sound comes in, takes a new tape when the rate moves
/// far enough from the primary's, swaps it in once written, and gives the tapes back after the repeats its feedback
/// allows, all at the blocks they happen on. The interaction tier counts the owner in the arena's margin while its
/// type is not Off, and gives its tapes back when it is set Off, in prepare / commit / finish around the owner's
/// audio-excluded section.
class Delay {
public:
	/// @brief The rate param. Neutral: 2^24, the neutral rate.
	static constexpr EffectParam kRate = params::kDelayRate;
	/// @brief The feedback param. Neutral: 2^30 (Q31 feedback).
	static constexpr EffectParam kFeedback = params::kDelayFeedback;

	/// @brief The most feedback a limited delay takes: 15/16 of the param's neutral, so its repeats always die away.
	static constexpr dsp::Q<31> kFeedbackLimit = dsp::q<31>(0.46875);

	/// @return @p feedback held to kFeedbackLimit.
	[[nodiscard]] static constexpr dsp::Q<31> limited_feedback(dsp::Q<31> feedback) {
		return std::min(feedback, kFeedbackLimit);
	}

	/// @brief One block's working state, as begin_block returns it: whether the delay sounds, the rate and feedback it
	/// plays at, and the owner's settings it plays with.
	struct State {
		bool active{};                 ///< a tape is held: process renders the block
		dsp::Q<24> rate{};             ///< the rate, synced when the settings sync it; 1.0 is the neutral rate
		dsp::Q<31> feedback{};         ///< the feedback; below 256 (raw) the delay does not start
		int32_t analog_saturation = 8; ///< the analog feedback's drive, which the owner kind sets
		bool ping_pong{true};
		bool analog{false};
	};

	/// @brief Build a delay whose tapes come from, and go back to, @p arena.
	/// @param arena The arena; must outlive the delay.
	explicit Delay(DelayArena& arena);
	Delay(const Delay&) = delete;
	Delay& operator=(const Delay&) = delete;

	/// @brief Whether either tape is sounding.
	/// @return True if either tape is sounding.
	[[nodiscard]] constexpr bool is_active() const { return primary_.is_active() || secondary_.is_active(); }
	/// @brief The wraps left before the tapes are given back.
	/// @return The count, 0 when the delay is not sounding; std::nullopt when the feedback never lets it stop.
	[[nodiscard]] constexpr std::optional<uint8_t> repeats_until_abandon() const { return repeats_until_abandon_; }

	/// @brief [render] Begins a block: starts or stops the delay, and takes or gives back its tapes, for the block's
	/// @p rate and @p feedback; counts a block in the arena when the delay is Off but was asked to sound.
	/// @param rate The rate the owner derived; synced to @p settings' level and type when they sync it.
	/// @param feedback The feedback the owner derived.
	/// @param settings The owner's delay settings.
	/// @param tick_inverse The playback handler's time-per-internal-tick inverse.
	/// @param sound_coming_in Whether sound comes into the delay this block.
	/// @return The block's working state, for process.
	[[nodiscard]] State begin_block(dsp::Q<24> rate, dsp::Q<31> feedback, const DelayState& settings,
	                                uint32_t tick_inverse, bool sound_coming_in = true);
	/// @brief [render] Renders one block of the delay into @p buffer: the rate's settling and a secondary tape before
	/// the processor's block; the swap and the abandon count after it.
	/// @param buffer The block, processed in place.
	/// @param state The state begin_block returned.
	/// @param stereo Whether the engine renders in stereo: ping-pong crosses channels only then.
	void process(std::span<dsp::StereoSample> buffer, const State& state, bool stereo);
	/// @brief Gives both tapes back to the arena. The render's, or an owner's inside its audio-excluded section.
	void discard_buffers();

	/// @brief [task] Before the section: the arena's change for @p type, counting the owner in or out.
	/// @param type The delay type the owner is changing to.
	/// @return The change, for commit and finish.
	[[nodiscard]] DelayChange prepare(DelayType type);
	/// @brief [task] Inside the section: gives the tapes back and closes the owner's slot when @p type is Off;
	/// otherwise opens or updates its slot, reserving the largest of a neutral-rate tape, @p reserve_frames (the tape
	/// its settings need) and the largest tape it has taken; then commits the arena's change.
	/// @param type The delay type the owner is changing to.
	/// @param change What prepare returned.
	/// @param reserve_frames The tape, in frames, the owner's settings need.
	void commit(DelayType type, DelayChange& change, std::size_t reserve_frames = 0);
	/// @brief [task, inside the section] Updates a counted owner's reserve to @p frames, as commit does.
	/// @param frames The tape, in frames, the owner's settings need.
	void set_reserve(std::size_t frames);
	/// @brief [task] After the section: returns what the change lent or detached.
	/// @param change What commit filled in.
	void finish(DelayChange& change);
	/// @brief Whether the owner is counted on in the arena's margin.
	/// @return True if counted.
	[[nodiscard]] bool counted() const { return counted_; }
	/// @brief The reserve for @p frames: at least a neutral-rate tape and the largest tape taken.
	/// @param frames The tape, in frames, the owner's settings need.
	/// @return The reserve, in frames.
	[[nodiscard]] std::size_t reserve_for(std::size_t frames) const;
	/// @brief The owner's reserve in the arena.
	/// @return The reserve, in frames, while counted; else 0.
	[[nodiscard]] std::size_t reserve() const { return counted_ ? arena_->reserve(slot_) : 0; }

private:
	/// @brief Starts the delay (a secondary tape at @p rate) or stops it (both tapes back) when @p active changes; an
	/// active delay with nothing written yet swaps a secondary sized for an old rate for one at @p rate.
	void inform_whether_active(bool active, dsp::Q<24> rate);
	void copy_secondary_to_primary();
	/// @brief Takes a secondary tape native to @p rate, unless it would be the primary's size; makes the native rates
	/// precise, relative to each other when @p relative.
	void initialize_secondary_buffer(uint32_t rate, bool relative);
	/// @brief Sets the wraps left before the tapes are given back, from @p feedback.
	void set_time_to_abandon(dsp::Q<31> feedback);
	/// @brief Counts a wrap down; gives the tapes back at the last one. A delay that never abandons counts nothing.
	void has_wrapped();
	void prepare_to_begin_writing();
	/// @brief A tape for @p rate from the arena: none when its ideal size is @p refuse_size, nor when the arena has no
	/// room.
	/// @param rate The delay's rate.
	/// @param refuse_size An ideal size at which to take nothing; std::nullopt to refuse none.
	/// @return The tape, or std::nullopt.
	[[nodiscard]] std::optional<dsp::fixed::DelayTape> take_tape(uint32_t rate, std::optional<std::size_t> refuse_size);
	/// @brief Gives @p tape's storage back to the arena, if it has any.
	/// @param tape The tape to release.
	void give_back(dsp::fixed::DelayTape& tape);
	[[nodiscard]] constexpr int32_t amount_to_write_before_reading_begins() const {
		return static_cast<int32_t>(secondary_.size());
	}

	DelayArena* arena_;
	std::size_t slot_ = 0;          ///< the owner's reserve in the arena, while counted
	std::size_t largest_taken_ = 0; ///< the largest tape taken since the owner was counted, in frames
	dsp::fixed::DelayTape primary_;
	dsp::fixed::DelayTape secondary_;
	/// The block's DSP: the read, the feedback's shaping and high-pass, the mix and the writes.
	dsp::fixed::DelayProcessor processor_;
	uint32_t count_cycles_without_change_{};
	dsp::Q<24> user_rate_last_time_{};
	int32_t size_left_until_buffer_swap_{};
	dsp::Q<31> prev_feedback_{};
	/// Wraps left before the tapes are given back; std::nullopt never.
	std::optional<uint8_t> repeats_until_abandon_{0};
	bool counted_ = false;
};

} // namespace deluge::effects
