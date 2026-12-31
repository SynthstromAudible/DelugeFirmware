/*
 * Copyright © 2014-2023 Synthstrom Audible Limited, 2026 Synthstrom Audible Limited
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

module deluge.instruments.classic.audio.sources;

import std.compat;
import deluge.base.contract;
import deluge.dsp.core;
import deluge.dsp.fixed.interpolation;
import deluge.dsp.fixed.sample_read;
import deluge.dsp.fixed.timestretch;
import deluge.instruments.classic.audio.backend;
import deluge.instruments.classic.audio.ports;
import deluge.instruments.classic.state;
import deluge.synth.source;

namespace deluge::instruments::classic::audio::sources {

namespace {
using dsp::Q;
using dsp::fixed::sample_read::Increment;
using dsp::fixed::sample_read::LoopType;
using dsp::fixed::timestretch::Ratio;

/// The increment that plays a sample at its natural pitch, and the ratio that leaves it unstretched: 1.0 in UQ8.24.
constexpr Increment kNaturalPitch = Increment::one();
constexpr Ratio kUnstretched = Ratio::one();

// The amounts a sound holds are the amounts the manual stretch's factors cover
static_assert(state::kTimeStretchAmountLimit == dsp::fixed::timestretch::kManualStretchLimit);

/// A synced stretch this close to 1.0 (a tenth of an octave either way) plays unstretched while the sample keeps time.
// Raw: the bounds as recorded, UQ8.24 words
constexpr Ratio kNearlyUnstretchedLow = Ratio::from_raw(15653696);
constexpr Ratio kNearlyUnstretchedHigh = Ratio::from_raw(17981375);

/// @brief The increment (UQ8.24) a port's or the block's word holds.
constexpr Increment increment_of(uint32_t word) {
	// Raw: the port's and the block's increments are UQ8.24 words
	return Increment::from_raw(word);
}

/// The largest increment the port's drift correction reads, its signed word's largest, UQ8.24.
constexpr Increment kLargestDriftIncrement = increment_of(std::numeric_limits<int32_t>::max());

/// @brief The word the port takes for @p value (UQ8.24).
constexpr int32_t port_word(dsp::UQ<24> value) {
	// Raw: the port's increments and ratios are UQ8.24 words
	return static_cast<int32_t>(value.raw());
}

/// The shortest loop worth caching, in played frames: 50 ms at 44.1 kHz. A shorter one would not sound right cached.
constexpr uint64_t kShortestCachedLoop = 2205;

/// @brief A synced note's pitch and stretch, and what the port must still be asked.
struct SyncOutcome {
	detail::Rate rate;
	bool may_skip_stretch; ///< the stretch is near 1.0 with no manual pitch: unstretched if the sample keeps time
	bool correct_drift;    ///< the pitch alone syncs the sample: the port nudges it back onto the grid
};

/// @brief The pitch and stretch that fit a sample into a synced note.
/// @param sample_frames The sample's length at the system rate, frames.
/// @param note_frames The note's length, frames; not 0.
/// @param increment The played increment, UQ8.24.
/// @param neutral The increment that plays the sample at its natural pitch, UQ8.24.
/// @param independent Pitch and speed are independent: the stretch syncs the sample, else its pitch does.
/// @param undo The ratio undoing a manual pitch, when the pitch syncs the sample and the played pitch is not neutral.
SyncOutcome sync_rate(uint32_t sample_frames, uint32_t note_frames, Increment increment, Increment neutral,
                      bool independent, std::optional<Ratio> undo) {
	using namespace dsp::fixed::timestretch;
	if (independent) {
		const Ratio stretch = sync_stretch(sample_frames, note_frames);
		if (increment != neutral) {
			return {.rate = {.increment = increment, .stretch = undo_pitch(stretch, neutral, increment)},
			        .may_skip_stretch = false,
			        .correct_drift = false};
		}
		return {.rate = {.increment = increment, .stretch = stretch},
		        .may_skip_stretch = stretch >= kNearlyUnstretchedLow && stretch < kNearlyUnstretchedHigh,
		        .correct_drift = false};
	}
	return {.rate = {.increment = sync_pitch(increment, sample_frames, note_frames),
	                 .stretch = undo.value_or(kUnstretched)},
	        .may_skip_stretch = false,
	        .correct_drift = !undo.has_value()};
}

/// @brief @p frames scaled by @p factor (UQ8.24), floored.
constexpr uint64_t scaled(uint64_t frames, dsp::UQ<24> factor) {
	// Raw: a frame count times a UQ8.24 factor, shifted down 24
	return (frames * factor.raw()) >> 24;
}

/// @brief Whether a looping sample's loop is long enough to cache, played at @p per_frame.
/// @param points The loop's bounds, frames.
/// @param per_frame The sample frames a played frame moves, UQ.24; not 0.
bool loop_long_enough(ports::SamplePlaybackPort::LoopPoints points, uint64_t per_frame) {
	const auto loop_frames = static_cast<uint32_t>(std::abs(points.end - points.start));
	return (uint64_t{loop_frames} << 24) / per_frame >= kShortestCachedLoop;
}

/// @brief Adds a stereo-unison part's @p rendered block (mono, or interleaved for 2 @p Channels) across the
/// interleaved @p frames, panned by @p amplitude_l and @p amplitude_r (Q1.30).
template <int32_t Channels>
void fold_unison(std::span<Q<31>> frames, std::span<const Q<31>> rendered, Q<30> amplitude_l, Q<30> amplitude_r) {
	const size_t count = frames.size() / 2;
	for (size_t i = 0; i < count; i++) {
		if constexpr (Channels == 2) {
			backend::add_panned(&frames[2 * i], rendered[2 * i], rendered[(2 * i) + 1], amplitude_l, amplitude_r);
		}
		else {
			backend::add_panned(&frames[2 * i], rendered[i], amplitude_l, amplitude_r);
		}
	}
}
} // namespace

dsp::fixed::timestretch::Ratio detail::PitchUndo::ratio(Increment neutral, Increment increment) {
	if (increment != increment_ || neutral != neutral_) {
		neutral_ = neutral;
		increment_ = increment;
		ratio_ = dsp::fixed::timestretch::ratio_undoing_pitch(neutral, increment);
	}
	return ratio_;
}

Ratio SampleSource::free_stretch(Increment increment, Increment neutral) {
	const Ratio undone = port_->pitch_and_speed_independent() && increment != neutral
	                         ? pitch_undo_.ratio(neutral, increment)
	                         : kUnstretched;
	return dsp::fixed::timestretch::manual_stretch(undone,
	                                               state::time_stretch_amount_within(port_->time_stretch_amount()));
}

std::optional<detail::Rate> SampleSource::rate(Increment increment) {
	const Increment neutral = increment_of(static_cast<uint32_t>(port_->neutral_phase_increment()));
	const uint32_t ticks = port_->sequence_sync_length_ticks();
	if (ticks == 0) {
		return detail::Rate{.increment = increment, .stretch = free_stretch(increment, neutral)};
	}

	const auto sample_frames = static_cast<uint32_t>(port_->sample_length_at_system_sample_rate());
	const uint32_t note_frames = dsp::fixed::timestretch::note_frames(port_->time_per_internal_tick_big(), ticks);
	// No faster than 32 times its own length
	if ((sample_frames >> 5) > note_frames) {
		return std::nullopt;
	}

	const bool independent = port_->pitch_and_speed_independent();
	const std::optional<Ratio> undo =
	    !independent && increment != neutral ? std::optional{pitch_undo_.ratio(neutral, increment)} : std::nullopt;
	SyncOutcome outcome = sync_rate(sample_frames, note_frames, increment, neutral, independent, undo);
	// Unstretched for now while under 7.8 ms out of sync
	if (outcome.may_skip_stretch && std::abs(port_->num_samples_lagging_behind_sync()) < (port_->sample_rate() >> 7)) {
		outcome.rate.stretch = kUnstretched;
	}
	if (outcome.correct_drift) {
		// The drift correction reads a signed word: a saturated pitch reaches it as the largest it can read
		const Increment pitch = std::min(outcome.rate.increment, kLargestDriftIncrement);
		outcome.rate.increment =
		    increment_of(port_->adjust_pitch_to_correct_drift_from_sync(static_cast<uint32_t>(port_word(pitch))));
	}
	return outcome.rate;
}

int32_t SampleSource::late_start_frames(const backend::SourceBlock& block) {
	if (port_->is_stretch_repeat_mode()) {
		return static_cast<int32_t>(port_->synced_num_samples_in());
	}
	// Where the unmodulated pitch (vibrato left out) and its own stretch would have played to
	// Raw: the block's increment words are UQ8.24
	const Increment stored = increment_of(block.sample.phase_increment_stored_value.raw());
	const Increment neutral = increment_of(static_cast<uint32_t>(port_->neutral_phase_increment()));
	const uint64_t at_pitch = scaled(port_->pending_samples_late(), stored);
	return static_cast<int32_t>(scaled(at_pitch, free_stretch(stored, neutral)));
}

synth::SourceRenderResult SampleSource::render(const backend::SourceBlock& block) {
	// Raw: the block's increment word is the sample's increment, UQ8.24
	const std::optional<detail::Rate> rate = this->rate(increment_of(block.phase_increment.raw()));
	if (!rate) {
		return synth::SourceRenderResult::Unassign;
	}

	// Unmuted mid-note: start where the note would be by now
	const bool late = port_->pending_samples_late() != 0;
	if (late) [[unlikely]] {
		switch (port_->attempt_late_start(late_start_frames(block), block.num_samples)) {
		case ports::SamplePlaybackPort::LateStartOutcome::Failure:
			return synth::SourceRenderResult::Unassign;
		case ports::SamplePlaybackPort::LateStartOutcome::Wait:
			return synth::SourceRenderResult::Skip;
		case ports::SamplePlaybackPort::LateStartOutcome::Ok:
			break;
		}
	}

	const LoopType loop = port_->looping_type();
	// Interpolation runs only when the pitch moves
	int32_t interpolation = dsp::fixed::kInterpolationMaxNumSamples;
	if (rate->increment != kNaturalPitch) {
		interpolation = port_->interpolation_buffer_size(static_cast<uint32_t>(port_word(rate->increment)));
		// The cache is set up once, on the first block, where the rate is known: a short loop, a glide, a
		// changeable source patched to pitch or a rate too slow to move in a played frame (a cache's length is
		// its frames over the rate) rules it out
		const uint64_t per_frame = dsp::fixed::timestretch::combined_increment(rate->stretch, rate->increment);
		const bool may_cache = !port_->done_first_render_yet() && !late && per_frame != 0
		                       && block.sample.porta_envelope_pos == backend::kNoPorta
		                       && (loop == LoopType::None || loop_long_enough(port_->loop_points(), per_frame))
		                       && !block.sample.pitch_mod_disallows_cache;
		if (may_cache
		    && !port_->possibly_set_up_cache(port_word(rate->increment), port_word(rate->stretch),
		                                     block.sample.priority_rating, loop)) {
			return synth::SourceRenderResult::Unassign;
		}
	}

	// A stereo-unison part renders into the voice's scratch, then pans across the interleaved buffer
	const int32_t channels = port_->num_channels();
	const auto frames = static_cast<size_t>(block.num_samples);
	Q<31>* target = block.osc_buffer;
	if (block.stereo_unison) [[unlikely]] {
		contract::audit(2 * frames <= block.stereo_scratch.size());
		target = block.stereo_scratch.data();
		std::ranges::fill(block.stereo_scratch.first(frames * static_cast<size_t>(channels)), Q<31>{});
	}

	const bool still_active =
	    port_->render(target, block.num_samples, loop, port_word(rate->increment), port_word(rate->stretch),
		              block.source_amplitude, block.amplitude_increment, interpolation, block.sample.priority_rating);

	if (block.stereo_unison) {
		const std::span<Q<31>> out{block.osc_buffer, 2 * frames};
		const std::span<const Q<31>> rendered = block.stereo_scratch.first(frames * 2);
		if (channels == 2) {
			fold_unison<2>(out, rendered, block.amplitude_l, block.amplitude_r);
		}
		else {
			fold_unison<1>(out, rendered, block.amplitude_l, block.amplitude_r);
		}
	}
	return still_active ? synth::SourceRenderResult::Active : synth::SourceRenderResult::Unassign;
}

} // namespace deluge::instruments::classic::audio::sources
