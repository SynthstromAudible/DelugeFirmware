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

#include "project/lane_view.h"
#include "project/param_automation.h"
#include "project/param_layers.h"

#include <cstdint>
#include <limits>
#include <optional>

/// The cursor that plays a lane: a play state stepped over a read-only view of the lane's nodes. It reaches no
/// collection and notifies nothing; while recording it writes only the working copy it is handed.
namespace deluge::project::lane_play {

inline constexpr uint32_t kSamplesToClearAfterRecord = 8820;                      ///< 200 ms
inline constexpr uint32_t kSamplesToIgnoreAfterBeginOverride = 9200;              ///< 200 ms and a little
inline constexpr int32_t kUninterpolatedNodeCancelsOverridingAfterSamples = 6630; ///< 150 ms
inline constexpr int32_t kOverrideDurationMagnitudeInterpolating = 15; ///< an override eases out over 2^15 samples
inline constexpr int32_t kNoNextNode = 2147483647;                     ///< a lane with no nodes has no next one

/// @brief The most a ramp moves in one block either way (#5425's limit): twice the widest difference of two values, so
///        a ramp between any two nodes in range reaches its end.
inline constexpr int64_t kMaxBlockIncrement = 2 * int64_t{std::numeric_limits<uint32_t>::max()};

/// @brief What a lane plays now and how it moves: its value, its interpolation toward the next node, its override. Its
///        64-bit words are kept as 32-bit halves, so it is 4-byte aligned and 32 bytes, as a node is.
struct PlayState {
	int32_t value{}; ///< what plays: the wide value, clamped to the param's range
	float increment_float{};
	float remainder_float{};
	uint32_t overriding{}; ///< 0 off, 1 latched until a node, else the sample time the override began
	/// The increment per half tick, low and high halves: read and write it through the accessors.
	uint32_t increment_low{};
	uint32_t increment_high{};
	/// The unclamped value a ramp runs on, low and high halves, so a ramp past a limit holds there until its line comes
	/// back into range. A value set alone (one this does not clamp to) is its own wide value: see unclamped().
	uint32_t wide_low{};
	uint32_t wide_high{};

	/// @brief The increment per half tick.
	[[nodiscard]] constexpr int64_t increment_per_half_tick() const { return join(increment_low, increment_high); }
	constexpr void set_increment_per_half_tick(int64_t increment) { split(increment, increment_low, increment_high); }
	/// @brief The unclamped value a ramp runs on (unclamped() is what a ramp continues from).
	[[nodiscard]] constexpr int64_t wide() const { return join(wide_low, wide_high); }
	/// @brief Whether it is moving toward a node.
	[[nodiscard]] constexpr bool interpolating() const {
		return (increment_low | increment_high) != 0 || increment_float != 0.0f;
	}
	/// @brief Stop moving: the value stays where it is.
	constexpr void stop_interpolating() {
		increment_low = 0;
		increment_high = 0;
		increment_float = 0.0f;
		remainder_float = 0.0f;
	}
	/// @brief The value a ramp continues from: the wide value while it still plays as `value` in @p range, else
	///        `value`.
	[[nodiscard]] constexpr int64_t unclamped(ParamRange range = kFullRange) const {
		const int64_t held = wide();
		return clamp_to(range, held) == value ? held : value;
	}
	/// @brief Play @p wide_value, clamped to @p range.
	constexpr void set(int64_t wide_value, ParamRange range = kFullRange) {
		split(wide_value, wide_low, wide_high);
		value = clamp_to(range, wide_value);
	}

private:
	[[nodiscard]] static constexpr int64_t join(uint32_t low, uint32_t high) {
		return static_cast<int64_t>((uint64_t{high} << 32) | low);
	}
	static constexpr void split(int64_t word, uint32_t& low, uint32_t& high) {
		const auto bits = static_cast<uint64_t>(word);
		low = static_cast<uint32_t>(bits);
		high = static_cast<uint32_t>(bits >> 32);
	}
};
static_assert(sizeof(PlayState) == 32 && alignof(PlayState) == 4);

/// @brief The recording facts the drift-back reads.
struct Recording {
	bool active{};         ///< recording now
	bool arranging_song{}; ///< recording to the arrangement, and the lane is the song's
	int32_t ticks_to_clear{};
	int32_t cut_pos{}; ///< where playback will cut
};

/// @brief Where and how a lane is played.
struct Context {
	int32_t pos{};    ///< the last processed position
	int32_t length{}; ///< the loop length (kNoNextNode for none)
	bool reversed{};
	bool pingponged{};
	bool may_interpolate{true};
	bool must_update_at_every_node{};
	bool float_interpolation{}; ///< the lane interpolates in float (a param whose owner asks for it)
	uint32_t now{};             ///< the audio sample timer
	Recording recording{};
};

/// @brief Play @p lane from @p where's position: its value there, interpolating toward the next node in the direction
///        of play. Cancels any override; a lane with no nodes keeps its value.
/// @return Whether it played the lane (it has nodes): the caller then notifies, as for any value it set.
bool seek(LaneView lane, PlayState& state, const Context& where);
/// @brief Take @p lane's value at @p pos, leaving the interpolation and override as they are.
/// @return Whether the value changed (false for a lane with no nodes, which keeps its value).
bool grab(LaneView lane, PlayState& state, int32_t pos, int32_t length);
/// @brief Move an interpolation on by @p samples at @p time_per_tick_inverse (Q31 ticks per sample), playing it within
///        the param's @p range.
/// @return Whether the value changed.
bool tick_samples(PlayState& state, int32_t samples, int32_t time_per_tick_inverse, ParamRange range = kFullRange);
/// @brief Move an interpolation on by @p ticks, playing it within the param's @p range.
/// @return Whether the value changed.
bool tick_ticks(PlayState& state, int32_t ticks, ParamRange range = kFullRange);
/// @brief Turn an interpolation round, as the direction of play turns at a ping-pong.
void reverse_interpolation(PlayState& state);
/// @brief Set up the interpolation from @p state's value toward @p next_value (unclamped) at @p next_pos, from @p pos,
///        as an override eases out, for a param of @p range.
void setup_interpolation(PlayState& state, int32_t next_pos, int64_t next_value, int32_t length, int32_t pos,
                         bool reversed, bool float_interpolation, uint32_t now, ParamRange range = kFullRange);
/// @brief @p value × @p fraction / 2^32, rounded half up, exact for every int64 @p value (#5425's
///        multiplyByFractionRounded).
[[nodiscard]] int64_t multiply_by_fraction_rounded(int64_t value, uint32_t fraction);
/// @brief @p increment_per_half_tick over @p half_ticks, held to ±kMaxBlockIncrement (#5425's
///        saturatingAutomationIncrement).
[[nodiscard]] int64_t saturating_increment(int64_t increment_per_half_tick, int64_t half_ticks);
/// @brief A block's increment: @p increment_per_half_tick at @p time_per_tick_inverse (ticks per sample, Q32) over
///        @p samples (#5425's automationSampleIncrement).
[[nodiscard]] int64_t sample_increment(int64_t increment_per_half_tick, uint32_t time_per_tick_inverse,
                                       int32_t samples);
/// @brief What one step of the cursor did, for the caller to act on.
struct Step {
	int32_t ticks_to_next{kNoNextNode};
	bool at_node{};                   ///< the cursor reached a node (the caller's checks on the lane's end run then)
	std::optional<int32_t> old_value; ///< set when the cursor jumped to a node's value (the caller notifies)
	bool stray{};                ///< a trailing node at or past the length was played without (the caller posts it)
	bool copy_written{};         ///< the drift-back wrote the working copy
	bool latched_without_copy{}; ///< a latch reached a node while recording with no working copy to write
};

/// @brief The cursor at @p where's position: nothing until a node is reached; at a node, the jump, the override and
///        latch rules, and the interpolation toward the next node; while recording with @p copy, the drift-back that
///        writes the reached node, inserts one where the clearing ends and deletes redundant nodes in a run, in @p
///        copy.
/// @param lane What plays: the published lane, or a lane the caller may change (the model's on the interaction tier).
///        With @p copy, it must be @p copy's own nodes: the reached node is found in @p lane and written in @p copy.
/// @param plays_published Whether @p lane is a published lane, which cannot change: a trailing node at or past the
///        length is then played without, and flagged.
Step step(LaneView lane, PlayState& state, const Context& where, DocAutoParam* copy, bool plays_published);

/// @brief Delete the node before @p last_i when it lies on the straight or flat run to it.
/// @param could_loop_back Whether the run may wrap from the lane's start back to its end.
/// @return Whether a node was deleted.
bool delete_redundant_node_in_linear_run(LaneFrame frame, DocAutoParam& lane, int32_t last_i, int32_t length,
                                         bool could_loop_back = true);
/// @brief As above, for a lane whose node reference and range the caller has: a node's value is @p reference plus its
/// offset, clamped to @p range.
bool delete_redundant_node_in_linear_run(int64_t reference, ParamRange range, DocAutoParam& lane, int32_t last_i,
                                         int32_t length, bool could_loop_back = true);

/// @brief The override time an override taken @p now carries (0 and 1 are reserved: off and latched).
[[nodiscard]] uint32_t override_stamp(uint32_t now);
/// @brief Override the lane from @p now: the value set by hand holds for a moment before the lane is followed again.
void override_from(PlayState& state, uint32_t now);
/// @brief Latch the lane: it holds its value until the cursor reaches a node.
void latch(PlayState& state);
/// @brief Stop overriding and latching.
void cancel_override(PlayState& state);

} // namespace deluge::project::lane_play
