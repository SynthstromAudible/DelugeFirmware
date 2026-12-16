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

#include "project/lane_play.h"
#include "project/edit_guard.h"
#include "project/lane_view.h"
#include "project/param_automation.h"
#include "project/param_edit.h"
#include "project/param_layers.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <iterator>
#include <limits>

namespace deluge::project::lane_play {

namespace {

/// The most samples a block's increment takes on the 32-bit path, which then needs no overflow check.
constexpr int32_t kMaxNarrowSamples = 1 << 24;

/// The high word of @p a × @p b, rounded half up: ARM's `smmulr`, a Q31 × Q31 multiply.
constexpr int32_t high_word_r(int32_t a, int32_t b) {
	return static_cast<int32_t>(((static_cast<int64_t>(a) * b) + (int64_t{1} << 31)) >> 32);
}

/// The whole part of @p increment added to the carried remainder; the fraction stays carried.
int64_t consume_float_increment(PlayState& state, float increment) {
	state.remainder_float += increment;
	const float whole = std::trunc(state.remainder_float);
	state.remainder_float -= whole;
	return static_cast<int64_t>(
	    std::clamp(whole, -static_cast<float>(kMaxBlockIncrement), static_cast<float>(kMaxBlockIncrement)));
}

/// Add @p increment to the wide value; what plays is it clamped, so a ramp past a limit holds there.
bool apply_increment(PlayState& state, int64_t increment, ParamRange range) {
	if (increment == 0) {
		return false;
	}
	const int32_t old = state.value;
	state.set(add_saturating(state.unclamped(range), increment), range);
	return state.value != old;
}

/// Limit the increment to @p limit either way while an override eases out; within the limit the override ends.
void limit_increment(PlayState& state, int32_t limit, bool float_interpolation) {
	if (float_interpolation) [[unlikely]] {
		if (state.increment_float > static_cast<float>(limit)) {
			state.increment_float = static_cast<float>(limit);
		}
		else if (state.increment_float < static_cast<float>(-limit)) {
			state.increment_float = static_cast<float>(-limit);
		}
		else {
			state.overriding = 0;
		}
		return;
	}
	const int64_t increment = state.increment_per_half_tick();
	if (increment > limit) {
		state.set_increment_per_half_tick(limit);
	}
	else if (increment < -limit) {
		state.set_increment_per_half_tick(-limit);
	}
	else {
		state.overriding = 0;
	}
}

} // namespace

int64_t multiply_by_fraction_rounded(int64_t value, uint32_t fraction) {
	// value = high × 2^32 + low: the high part's product is whole and fits int64; the low part's, rounded, fits uint64
	const int64_t high = value >> 32;
	const uint64_t low = static_cast<uint32_t>(value);
	const uint64_t low_part = ((low * fraction) + (uint64_t{1} << 31)) >> 32;
	return (high * static_cast<int64_t>(fraction)) + static_cast<int64_t>(low_part);
}

int64_t saturating_increment(int64_t increment_per_half_tick, int64_t half_ticks) {
	int64_t increment = 0;
	if (__builtin_mul_overflow(increment_per_half_tick, half_ticks, &increment)) {
		return ((increment_per_half_tick < 0) != (half_ticks < 0)) ? -kMaxBlockIncrement : kMaxBlockIncrement;
	}
	return std::clamp(increment, -kMaxBlockIncrement, kMaxBlockIncrement);
}

int64_t sample_increment(int64_t increment_per_half_tick, uint32_t time_per_tick_inverse, int32_t samples) {
	const int64_t half_ticks = int64_t{6} * samples;
	const bool narrow = increment_per_half_tick >= std::numeric_limits<int32_t>::min()
	                    && increment_per_half_tick <= std::numeric_limits<int32_t>::max()
	                    && time_per_tick_inverse <= static_cast<uint32_t>(std::numeric_limits<int32_t>::max())
	                    && samples >= 0 && samples <= kMaxNarrowSamples;
	if (narrow) [[likely]] {
		// |a 32-bit rate| × 6 × at most 2^24 samples is below 2^58: no overflow to check, only the block's limit
		const int64_t increment = int64_t{high_word_r(static_cast<int32_t>(increment_per_half_tick),
		                                              static_cast<int32_t>(time_per_tick_inverse))}
		                          * half_ticks;
		return std::clamp(increment, -kMaxBlockIncrement, kMaxBlockIncrement);
	}
	return saturating_increment(multiply_by_fraction_rounded(increment_per_half_tick, time_per_tick_inverse),
	                            half_ticks);
}

void setup_interpolation(PlayState& state, int32_t next_pos, int64_t next_value, int32_t length, int32_t pos,
                         bool reversed, bool float_interpolation, uint32_t now, ParamRange range) {
	if (state.overriding == 1) {
		return; // latched until a node is reached: no interpolating
	}
	const int64_t half_distance = (next_value >> 1) - (state.unclamped(range) >> 1);
	if (half_distance == 0) {
		return;
	}
	int32_t ticks = next_pos - pos;
	if (reversed) {
		ticks = -ticks;
	}
	if (ticks <= 0) {
		ticks += length;
	}
	if (float_interpolation) [[unlikely]] {
		state.increment_float = static_cast<float>(half_distance) / static_cast<float>(ticks);
	}
	else {
		state.set_increment_per_half_tick(half_distance / ticks);
	}
	if (state.overriding != 0) {
		// An override eases out: the increment is held to a limit that grows with the time since it began
		auto since = static_cast<int32_t>(now - state.overriding - kSamplesToIgnoreAfterBeginOverride);
		if (since >= (1 << kOverrideDurationMagnitudeInterpolating)) {
			state.overriding = 0;
		}
		else {
			since = std::max(since, int32_t{0});
			limit_increment(state, since << (26 - kOverrideDurationMagnitudeInterpolating), float_interpolation);
		}
	}
}

bool seek(LaneView lane, PlayState& state, const Context& where) {
	state.stop_interpolating();
	state.overriding = 0;
	if (lane.empty()) {
		return false;
	}
	state.set(wide_value_at_pos(lane, static_cast<uint32_t>(where.pos), where.length, where.reversed), lane.range);
	int32_t right = lane.first_at_or_after(where.pos + static_cast<int32_t>(!where.reversed));
	if (right == lane.size()) {
		right = 0;
	}
	// The node to the right decides whether the stretch interpolates, whichever way it is played
	if (lane[right].interpolated()) {
		int32_t next = right;
		if (where.reversed) {
			next = (right == 0) ? lane.size() - 1 : right - 1;
		}
		setup_interpolation(state, lane[next].pos, lane.wide_value(next), where.length, where.pos, where.reversed,
		                    where.float_interpolation, where.now, lane.range);
	}
	return true;
}

bool grab(LaneView lane, PlayState& state, int32_t pos, int32_t length) {
	if (lane.empty()) {
		return false;
	}
	const int32_t old = state.value;
	state.set(wide_value_at_pos(lane, static_cast<uint32_t>(pos), length), lane.range);
	return state.value != old;
}

bool tick_samples(PlayState& state, int32_t samples, int32_t time_per_tick_inverse, ParamRange range) {
	if (!state.interpolating()) {
		return false;
	}
	int64_t increment = 0;
	if (const int64_t per_half_tick = state.increment_per_half_tick(); per_half_tick != 0) [[likely]] {
		increment = sample_increment(per_half_tick, static_cast<uint32_t>(time_per_tick_inverse), samples);
	}
	else {
		const float half_ticks =
		    static_cast<float>(time_per_tick_inverse) * (1.0f / 4294967296.0f) * 6.0f * static_cast<float>(samples);
		increment = consume_float_increment(state, state.increment_float * half_ticks);
	}
	return apply_increment(state, increment, range);
}

bool tick_ticks(PlayState& state, int32_t ticks, ParamRange range) {
	if (!state.interpolating()) {
		return false;
	}
	const int64_t half_ticks = int64_t{2} * ticks;
	const int64_t increment =
	    (state.increment_per_half_tick() != 0)
	        ? saturating_increment(state.increment_per_half_tick(), half_ticks)
	        : consume_float_increment(state, state.increment_float * static_cast<float>(half_ticks));
	return apply_increment(state, increment, range);
}

void reverse_interpolation(PlayState& state) {
	state.set_increment_per_half_tick(-state.increment_per_half_tick());
	state.increment_float = -state.increment_float;
	state.remainder_float = -state.remainder_float;
}

namespace {

/// The latch's end: it eases out from the clearing time before now (0 and 1 mean off and latched).
void end_latch(PlayState& state, uint32_t now) {
	state.overriding = now - kSamplesToClearAfterRecord;
	if (state.overriding <= 1) {
		state.overriding = 0xFFFFFFFF;
	}
}

/// What follows the override rules at a reached node.
enum class Then : uint8_t { PLAY, LEAVE, RECORD };

} // namespace

Step step(LaneView lane, PlayState& state, const Context& where, DocAutoParam* copy, bool plays_published) {
	Step result;
	if (lane.empty()) {
		return result;
	}
	const int32_t pos = where.pos;
	const int32_t length = where.length;
	const bool reversed = where.reversed;
	// The offset that gives a value: the view's reference is the copy's too
	auto offset_of = [&lane](int32_t value) { return add_saturating(value, -lane.reference); };

	// No node should be at or past the length; a published lane, which cannot change, plays without it
	if (plays_published && lane[lane.size() - 1].pos >= length) {
		result.stray = true;
		lane.nodes = lane.nodes.first(lane.nodes.size() - 1);
		if (lane.empty()) {
			return result;
		}
	}

	// The node here or next in the direction of play: reversed, the search is one to the left of the lower bound
	int32_t i_reached = lane.first_at_or_after(pos + static_cast<int32_t>(reversed)) - static_cast<int32_t>(reversed);
	if (i_reached < 0) {
		i_reached += lane.size();
	}
	else if (i_reached >= lane.size()) {
		i_reached = 0;
	}
	const RelativeParamNode* reached = &lane[i_reached];
	if (int32_t until = reached->pos - pos; until != 0) {
		if (reversed) {
			until = -until;
		}
		if (until < 0) {
			until += length;
		}
		result.ticks_to_next = until;
		return result;
	}

	result.at_node = true;
	int64_t value_reached = lane.wide_value(i_reached);
	bool no_jump = reached->interpolated() && where.may_interpolate;
	state.stop_interpolating();

	int32_t i_right = (i_reached + 1 >= lane.size()) ? 0 : i_reached + 1;
	const RelativeParamNode* next = &lane[i_right];
	if (reversed) {
		const int32_t i_left = (i_reached == 0) ? lane.size() - 1 : i_reached - 1;
		if (!no_jump) {
			value_reached = lane.wide_value(i_left); // reversed, a stepped stretch plays the value on its left
		}
		next = &lane[i_left];
	}

	Then then = Then::PLAY;
	if (state.overriding == 1) {
		// Latched: recording writes over the node; otherwise the latch ends here, and nothing else happens yet
		if (where.recording.active) {
			then = Then::RECORD;
		}
		else {
			end_latch(state, where.now);
			then = Then::LEAVE;
		}
	}
	else if (state.overriding != 0) {
		const auto since_end = static_cast<int32_t>(where.now - state.overriding - kSamplesToIgnoreAfterBeginOverride);
		if (since_end <= 0 && !where.recording.active) {
			then = Then::LEAVE;
		}
		else {
			const bool cancel = (!where.may_interpolate || !next->interpolated())
			                    && since_end >= kUninterpolatedNodeCancelsOverridingAfterSamples;
			if (cancel) {
				state.overriding = 0;
			}
			else if (where.recording.active) {
				then = Then::RECORD;
			}
		}
	}

	if (then == Then::RECORD) {
		if (copy == nullptr) {
			result.latched_without_copy = true;
			then = Then::LEAVE;
		}
		else {
			result.copy_written = true;
			auto& nodes = copy->write_nodes();
			RelativeParamNode& written = nodes[i_reached];
			reached = &written;

			int32_t ticks_til_next = next->pos - reached->pos;
			if (reversed) {
				ticks_til_next = -ticks_til_next;
			}
			if (ticks_til_next < 0) {
				ticks_til_next += length;
			}
			int32_t ticks_to_clear = where.recording.ticks_to_clear;
			int32_t ends_pos = 0;
			int64_t ends_offset = 0;
			bool interpolate_new = true;
			const bool clears_past_next = ticks_til_next > ticks_to_clear;
			bool inserting = clears_past_next;
			if (clears_past_next) {
				bool value_needed = true;
				if (where.recording.arranging_song) {
					// Recording the song's lane into the arrangement: one node at the start, and only if none is there
					if (nodes.firstAtOrAfter(1) - 1 >= 0) {
						inserting = false;
						value_needed = false;
					}
					else {
						ends_pos = 0;
						interpolate_new = false;
					}
				}
				else {
					if (reversed) {
						ticks_to_clear = -ticks_to_clear;
					}
					ends_pos = reached->pos + ticks_to_clear;
					const int32_t cut = where.recording.cut_pos;
					if (reversed) {
						ends_pos = std::max(ends_pos, cut);
						if (ends_pos < 0) {
							ends_pos += length;
						}
					}
					else {
						if (ends_pos >= cut) {
							ends_pos = cut;
							interpolate_new = false;
						}
						if (ends_pos >= length) {
							ends_pos -= length;
						}
					}
				}
				if (value_needed) {
					LaneView copy_view = lane;
					copy_view.nodes = {nodes.begin(), nodes.end()};
					ends_offset =
					    offset_of(getValueAtPos(copy_view, static_cast<uint32_t>(ends_pos), length, reversed));
				}
			}
			else if (state.overriding == 1) {
				// The next node is within the clearing: the latch ends, easing out only toward an interpolated node
				if (!next->interpolated()) {
					state.overriding = 0;
				}
				else {
					end_latch(state, where.now);
				}
			}

			if (!where.pingponged) {
				written.set_offset(offset_of(state.value));
			}
			written.set_interpolated(true);
			no_jump = true;
			bool reget_next =
			    !reversed && delete_redundant_node_in_linear_run(lane.reference, lane.range, *copy, i_reached, length);
			if (inserting) {
				if (const int32_t i_new = nodes.insertSorted(ends_pos).value_or(-1); i_new != -1) {
					if (reversed) {
						if (i_new <= i_reached) {
							i_reached++;
						}
						reached = &nodes[i_reached];
					}
					i_right = i_new;
					RelativeParamNode& inserted = nodes[i_right];
					inserted.set_offset(ends_offset);
					inserted.set_interpolated(interpolate_new);
					next = &inserted;
					if (!reversed) {
						reget_next =
						    delete_redundant_node_in_linear_run(lane.reference, lane.range, *copy, i_right, length);
					}
				}
			}
			if (reget_next) {
				i_right = nodes.firstAtOrAfter(pos + 1);
				if (i_right == std::ssize(nodes)) {
					i_right = 0;
				}
				next = &nodes[i_right];
			}
		}
	}

	if (then != Then::LEAVE) {
		if ((!no_jump || where.must_update_at_every_node) && state.overriding == 0) {
			result.old_value = state.value;
			state.set(value_reached, lane.range);
		}
		if (where.may_interpolate && (reversed ? reached : next)->interpolated()) {
			setup_interpolation(state, next->pos, add_saturating(lane.reference, next->offset()), length, pos, reversed,
			                    where.float_interpolation, where.now, lane.range);
		}
	}

	int32_t ticks = next->pos - pos;
	if (reversed) {
		ticks = -ticks;
	}
	if (ticks <= 0) {
		ticks += length;
	}
	result.ticks_to_next = ticks;
	return result;
}

bool delete_redundant_node_in_linear_run(LaneFrame frame, DocAutoParam& lane, int32_t last_i, int32_t length,
                                         bool could_loop_back) {
	return delete_redundant_node_in_linear_run(node_reference(frame.baseline, lane), frame.range, lane, last_i, length,
	                                           could_loop_back);
}

bool delete_redundant_node_in_linear_run(int64_t reference, ParamRange range, DocAutoParam& lane, int32_t last_i,
                                         int32_t length, bool could_loop_back) {
	deluge_model_note_structural_edit(static_cast<uint8_t>(ModelEdit::NODE_KERNEL));
	auto& nodes = lane.write_nodes();
	const auto count = static_cast<int32_t>(std::ssize(nodes));
	if (count < 3) {
		return false;
	}
	auto value_of = [=](const RelativeParamNode& node) {
		return clamp_to(range, add_saturating(reference, node.offset()));
	};
	const RelativeParamNode& last = nodes[last_i];
	int32_t middle_i = last_i - 1;
	if (middle_i == -1) {
		if (!could_loop_back) {
			return false;
		}
		middle_i = count - 1;
	}
	const RelativeParamNode& middle = nodes[middle_i];
	if (!last.interpolated() && middle.interpolated()) {
		return false;
	}
	int32_t first_i = middle_i - 1;
	if (first_i == -1) {
		if (!could_loop_back) {
			return false;
		}
		first_i = count - 1;
	}
	const RelativeParamNode& first = nodes[first_i];
	const int32_t first_value = value_of(first);
	const int32_t middle_value = value_of(middle);
	const int32_t last_value = value_of(last);
	bool redundant = middle_value == first_value && (middle_value == last_value || !middle.interpolated());
	if (!redundant && middle.interpolated()) {
		// On the straight line from first to last: its share of the rise matches its share of the distance
		const float value_fraction = static_cast<float>((middle_value >> 1) - (first_value >> 1))
		                             / static_cast<float>((last_value >> 1) - (first_value >> 1));
		int32_t first_to_last = last.pos - first.pos;
		if (first_to_last <= 0) {
			first_to_last += length;
		}
		int32_t first_to_middle = middle.pos - first.pos;
		if (first_to_middle <= 0) {
			first_to_middle += length;
		}
		redundant =
		    std::round(value_fraction * static_cast<float>(first_to_last)) == static_cast<float>(first_to_middle);
	}
	if (redundant) {
		nodes.erase(nodes.begin() + middle_i);
	}
	return redundant;
}

uint32_t override_stamp(uint32_t now) {
	return (now <= 1) ? 0xFFFFFFFF : now; // 0 and 1 mean off and latched
}

void override_from(PlayState& state, uint32_t now) {
	state.overriding = override_stamp(now);
}

void latch(PlayState& state) {
	state.overriding = 1;
}

void cancel_override(PlayState& state) {
	state.overriding = 0;
}

} // namespace deluge::project::lane_play
