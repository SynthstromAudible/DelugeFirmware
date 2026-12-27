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

#include "effects/delay.h"
#include "effects/state.h"
#include "effects/words.h"
#include "plugin/memory_service.h"
#include "plugin/types/sync.h"

import std.compat;
import deluge.base.contract;
import deluge.dsp.core;
import deluge.dsp.fixed.delay;

namespace deluge::effects {

using dsp::fixed::DelayTape;

namespace {

/// Frames the rate must hold still before a tape is made at it: an eighth of a second at 44.1 kHz.
constexpr uint32_t kSettleFrames = 44100 >> 3;

/// The patching engine gives a feedback of 112 for a knob at its minimum, so 256 is the least that sounds.
constexpr dsp::Q<31> kLeastSoundingFeedback = dsp::q<31>(0x1p-23); // the word 256

/// One step of the abandon table: a feedback below @ref below leaves the delay sounding for @ref repeats wraps.
struct AbandonStep {
	dsp::Q<31> below;
	uint8_t repeats;
};

/// @return The step for feedback words below @p below_word: the table is written in the feedback param's words.
constexpr AbandonStep abandon_step(int32_t below_word, uint8_t repeats) {
	return {.below = dsp::Q<31>::from_raw(below_word), .repeats = repeats};
}

/// The wraps a delay sounds for after its sound stops, by its feedback; from the last step's feedback up it never
/// stops.
constexpr std::array<AbandonStep, 13> kAbandonSteps{{
    abandon_step(33554432, 1),
    abandon_step(100663297, 2),
    abandon_step(218103809, 3),
    abandon_step(318767104, 4),
    abandon_step(352321536, 5),
    abandon_step(452984832, 6),
    abandon_step(520093696, 9),
    abandon_step(637534208, 12),
    abandon_step(704643072, 13),
    abandon_step(771751936, 18),
    abandon_step(838860800, 24),
    abandon_step(939524096, 40),
    abandon_step(1040187392, 110),
}};

} // namespace

dsp::Q<24> synced_delay_rate(dsp::Q<24> rate, const DelayState& settings, uint32_t tick_inverse) {
	const plugin::SyncLevel sync_level = settings.sync_level;
	if (sync_level == plugin::SyncLevel::None) {
		return rate;
	}
	// The Q24 rate times the tick inverse read as signed Q31, rounded: Q23, widened for the sync type's 3/2 or 2/3. The
	// clamp and the level's shift are integer: a run-time shift.
	int64_t synced = mul_r(rate, dsp::Q<31>::from_raw(static_cast<int32_t>(tick_inverse))).raw();
	if (settings.sync_type == plugin::SyncType::Triplet) {
		synced = synced * 3 / 2;
	}
	else if (settings.sync_type == plugin::SyncType::Dotted) {
		synced = synced * 2 / 3;
	}
	// Limit to the biggest number we can store, after the sync type's scaling, so the shift below can't overflow.
	const int32_t limit = 2147483647 >> (plugin::index_of(sync_level) + 5);
	return dsp::Q<24>::from_raw(static_cast<int32_t>(std::min<int64_t>(synced, limit))
	                            << (plugin::index_of(sync_level) + 5));
}

TapeShape tape_shape(uint32_t rate, bool include_extra_space) {
	const auto [size, clamped] = DelayTape::ideal_size_for_rate(rate);
	const auto played = static_cast<std::size_t>(size);
	return {.size = played,
	        .frames = played + (include_extra_space ? static_cast<std::size_t>(DelayTape::kWriteLag) : 0),
	        .clamped = clamped};
}

DelayTape make_tape(std::span<dsp::StereoSample> storage, TapeShape shape, uint32_t rate) {
	DelayTape tape{storage.first(shape.frames), shape.size, rate};
	if (shape.clamped) {
		tape.make_native_rate_precise();
	}
	return tape;
}

namespace {

/// @return The count of blocks an Off delay was asked to sound, one for every delay; constant-initialised.
std::atomic<std::uint32_t>& off_silenced() {
	static std::atomic<std::uint32_t> count{0};
	return count;
}

/// @return The bytes of @p frames frames of tape.
constexpr std::size_t bytes_of(std::size_t frames) {
	return frames * sizeof(dsp::StereoSample);
}

} // namespace

void count_off_silenced() {
	off_silenced().fetch_add(1, std::memory_order_relaxed);
}

std::uint32_t off_silenced_blocks() {
	return off_silenced().load(std::memory_order_relaxed);
}

Delay::Delay(plugin::MemoryService& memory) : memory_{&memory} {
}

Delay::~Delay() {
	// A reservation left open holds its room in the host's tape arena for good.
	deluge::contract::expects(!counted_);
}

std::optional<DelayTape> Delay::take_tape(uint32_t rate, std::optional<std::size_t> refuse_size) {
	const TapeShape shape = tape_shape(rate, true);
	if (refuse_size == shape.size) {
		return std::nullopt;
	}
	// A tape larger than the owner's reserve (a rate its cables or automation moved) raises the reserve for the next.
	auto* storage = static_cast<dsp::StereoSample*>(memory_->take(reservation_, bytes_of(shape.frames)));
	if (storage == nullptr) {
		return std::nullopt;
	}
	if (shape.frames > largest_taken_.load(std::memory_order_relaxed)) {
		largest_taken_.store(shape.frames, std::memory_order_relaxed);
	}
	return make_tape({storage, shape.frames}, shape, rate);
}

void Delay::give_back(DelayTape& tape) {
	if (tape.is_active()) {
		memory_->give(reservation_, tape.begin(), bytes_of(tape.size_including_extra()));
		tape = {};
	}
}

void Delay::inform_whether_active(bool active, dsp::Q<24> rate) {
	const bool previously_active = is_active();
	const auto tape_rate = static_cast<uint32_t>(rate.raw());

	if (previously_active != active) {
		if (!active) {
			discard_buffers();
			return;
		}
		std::optional<DelayTape> tape = take_tape(tape_rate, std::nullopt);
		if (!tape) {
			return;
		}
		secondary_ = *tape;
		prepare_to_begin_writing();
		processor_.reset_high_pass();
		return;
	}

	// Already active, with nothing written yet: a secondary sized for a rate that has since changed is replaced
	// before writing starts.
	if (previously_active && !primary_.is_active() && secondary_.is_active()
	    && size_left_until_buffer_swap_ == amount_to_write_before_reading_begins()) {
		const auto [ideal_size, clamped] = DelayTape::ideal_size_for_rate(tape_rate);
		if (static_cast<std::size_t>(ideal_size) != secondary_.size()) {
			give_back(secondary_);
			std::optional<DelayTape> tape = take_tape(tape_rate, std::nullopt);
			if (!tape) {
				return;
			}
			secondary_ = *tape;
			prepare_to_begin_writing();
			processor_.reset_high_pass();
		}
	}
}

void Delay::copy_secondary_to_primary() {
	give_back(primary_);
	primary_ = secondary_;
	secondary_ = {};
}

void Delay::prepare_to_begin_writing() {
	size_left_until_buffer_swap_ = amount_to_write_before_reading_begins();
}

Delay::State Delay::begin_block(dsp::Q<24> rate, dsp::Q<31> feedback, const DelayState& settings, uint32_t tick_inverse,
                                bool sound_coming_in) {
	State state{.rate = rate,
	            .feedback = feedback,
	            .ping_pong = settings.ping_pong,
	            .analog = settings.type == DelayType::Analog};

	const bool off = settings.type == DelayType::Off;
	const bool sounds = kLeastSoundingFeedback <= feedback;
	if (off && sounds && sound_coming_in) {
		count_off_silenced();
	}
	// A delay that never abandons (std::nullopt) is still sounding.
	const bool might_sound = !off && sounds && (sound_coming_in || repeats_until_abandon_ != uint8_t{0});
	if (might_sound) {
		state.rate = synced_delay_rate(rate, settings, tick_inverse);
	}

	inform_whether_active(might_sound, state.rate);
	state.active = is_active(); // whether a tape was taken

	// When feedback has changed, or sound is coming in, reassess how long to leave the delay sounding for.
	if (state.active && (sound_coming_in || feedback != prev_feedback_)) {
		set_time_to_abandon(feedback);
		prev_feedback_ = feedback;
	}
	return state;
}

void Delay::set_time_to_abandon(dsp::Q<31> feedback) {
	const auto step =
	    std::ranges::find_if(kAbandonSteps, [feedback](const AbandonStep& s) { return feedback < s.below; });
	repeats_until_abandon_ = step == kAbandonSteps.end() ? std::nullopt : std::optional<uint8_t>{step->repeats};
}

void Delay::has_wrapped() {
	if (!repeats_until_abandon_) {
		return;
	}
	--*repeats_until_abandon_;
	if (*repeats_until_abandon_ == 0) {
		discard_buffers();
	}
}

void Delay::discard_buffers() {
	give_back(primary_);
	give_back(secondary_);
	prev_feedback_ = {};
	repeats_until_abandon_ = 0;
}

void Delay::initialize_secondary_buffer(uint32_t rate, bool relative) {
	std::optional<DelayTape> tape = take_tape(rate, primary_.size());
	if (!tape) {
		return;
	}
	secondary_ = *tape;
	if (relative) {
		primary_.make_native_rate_precise_relative_to(secondary_);
	}
	else {
		primary_.make_native_rate_precise();
		secondary_.make_native_rate_precise();
	}
	size_left_until_buffer_swap_ = static_cast<int32_t>(secondary_.size()) + 5;
}

void Delay::process(std::span<dsp::StereoSample> buffer, const State& state, bool stereo) {
	if (!state.active) {
		return;
	}

	if (state.rate != user_rate_last_time_) {
		user_rate_last_time_ = state.rate;
		count_cycles_without_change_ = 0;
	}
	else {
		count_cycles_without_change_ += buffer.size();
	}

	// The tapes' and the kernel's rate: the raw Q24 word.
	const int32_t rate_word = state.rate.raw();
	const auto rate = static_cast<uint32_t>(rate_word);

	// With one tape reading and writing, a second may be started at a new size.
	if (!secondary_.is_active()) {
		if (primary_.resampling() || rate != primary_.native_rate()) {
			// The rate has settled for a split second: a tape native to it.
			if (count_cycles_without_change_ >= kSettleFrames) {
				initialize_secondary_buffer(rate, true);
			}
			// At double the native rate or more the tape is needlessly large: a smaller one at the new rate.
			else if (rate >= (primary_.native_rate() << 1)) {
				initialize_secondary_buffer(rate, false);
			}
			// Below half the native rate the quality suffers: a tape whose native rate is half the new rate.
			else if (rate < primary_.native_rate() >> 1) {
				initialize_secondary_buffer(static_cast<uint32_t>(rate_word >> 1), false);
			}
		}
	}

	DelayTape* const growing = secondary_.is_active() ? &secondary_ : nullptr;
	const dsp::fixed::DelayBlockResult result = processor_.process(buffer, &primary_, growing,
	                                                               {.rate = rate_word,
	                                                                .feedback = state.feedback,
	                                                                .analog = state.analog,
	                                                                .analog_saturation = state.analog_saturation,
	                                                                .ping_pong = state.ping_pong,
	                                                                .render_in_stereo = stereo});

	if (growing != nullptr) {
		size_left_until_buffer_swap_ -= result.secondary_written;
		if (size_left_until_buffer_swap_ < 0) {
			copy_secondary_to_primary();
		}
	}

	if (result.wrapped) {
		has_wrapped();
	}
}

DelayChange Delay::prepare(DelayType type) {
	DelayChange change;
	if (type != DelayType::Off && !counted_) {
		change.acquired = memory_->reserve(bytes_of(kNeutralFrames));
	}
	return change;
}

std::size_t Delay::reserve_for(std::size_t frames) const {
	return std::max({kNeutralFrames, frames, largest_taken_.load(std::memory_order_relaxed)});
}

void Delay::commit(DelayType type, DelayChange& change, std::size_t reserve_frames) {
	if (type == DelayType::Off) {
		discard_buffers();
		change.releasing = std::exchange(reservation_, plugin::Reservation{});
		largest_taken_.store(0, std::memory_order_relaxed);
		counted_ = false;
		return;
	}
	if (!counted_ && change.acquired) {
		reservation_ = std::exchange(change.acquired, plugin::Reservation{});
		reserved_frames_ = kNeutralFrames;
		counted_ = true;
	}
	change.reserve_frames = counted_ ? reserve_for(reserve_frames) : 0;
}

void Delay::set_reserve(std::size_t frames) {
	if (counted_ && reserve_for(frames) != reserved_frames_) {
		reserved_frames_ = reserve_for(frames);
		memory_->resize(reservation_, bytes_of(reserved_frames_));
	}
}

void Delay::finish(DelayChange& change) {
	for (plugin::Reservation* r : {&change.releasing, &change.acquired}) {
		if (*r) {
			memory_->release(std::exchange(*r, plugin::Reservation{}));
		}
	}
	if (change.reserve_frames != 0 && counted_ && change.reserve_frames != reserved_frames_) {
		reserved_frames_ = change.reserve_frames;
		memory_->resize(reservation_, bytes_of(reserved_frames_));
	}
	change.reserve_frames = 0;
}

} // namespace deluge::effects
