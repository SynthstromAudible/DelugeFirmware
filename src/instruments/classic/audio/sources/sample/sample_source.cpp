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

#include "instruments/classic/audio/sources/sample/sample_source.h"

#include "board_config.h" // SSI_TX_BUFFER_NUM_SAMPLES
import deluge.instruments.classic.audio.backend;
#include "instruments/classic/audio/sources/sample/time_stretch_adjust.h"

import std.compat;
import deluge.dsp.core;
import deluge.base.contract;
import deluge.dsp.fixed.sample_format;
import deluge.dsp.fixed.interpolation;
import deluge.dsp.fixed.sample_read;
import deluge.dsp.fixed.timestretch;
import deluge.synth.source;

namespace deluge::synth {

// Late start, sync, caching and stereo unison, each a branch:
// NOLINTNEXTLINE(readability-function-cognitive-complexity)
SourceRenderResult SampleSource::render(const instruments::classic::audio::backend::SourceBlock& block) {
	dsp::Q<31>* __restrict__ osc_buffer = block.osc_buffer;
	const int32_t num_samples = block.num_samples;
	const dsp::Q<31> source_amplitude = block.source_amplitude;
	const dsp::Q<31> amplitude_increment = block.amplitude_increment;
	// Raw: the playback's speed and time-stretch maths are integer products of the increments' words
	uint32_t phase_increment = block.phase_increment.raw(); // mutated below by getPitchAndSpeedParams (by address)
	const uint32_t phase_increment_stored_value = block.sample.phase_increment_stored_value.raw();
	const bool stereo_unison = block.stereo_unison;
	const dsp::Q<30> amplitude_l = block.amplitude_l;
	const dsp::Q<30> amplitude_r = block.amplitude_r;
	const std::span<dsp::Q<31>> stereo_unison_scratch = block.stereo_scratch;

	const int32_t num_channels = port_->num_channels();

	// (The legacy TEST_SAMPLE_LOOP_POINTS fuzzing block was removed here: it mutated voice/sound state via
	// Voice&/paramManager, incompatible with the instruments::classic::audio::backend::Source contract. A debug-only
	// #ifdef, never in normal or golden builds; reintroduce app-side if wanted.)

	// First figure out the time-stretching amount.
	uint32_t time_stretch_ratio = 0;
	uint32_t note_length_in_samples = 0;

	bool still_ok = get_pitch_and_speed_params(&phase_increment, &time_stretch_ratio, &note_length_in_samples);
	if (!still_ok) {
		return SourceRenderResult::Unassign;
	}

	// If user unmuted mid-note...
	bool try_to_start_mid_note = port_->pending_samples_late() != 0u;
	if (try_to_start_mid_note) [[unlikely]] {

		int32_t raw_samples_late = 0;

		// Synced / STRETCH - it's super easy.
		if (port_->is_stretch_repeat_mode()) {
			raw_samples_late = static_cast<int32_t>(port_->synced_num_samples_in());
		}

		// Or, normal - it needs a bit more explanation.
		else {
			// We have to ignore any pitch modulation, aka the "patched" value for phaseIncrement: we have to
			// use phaseIncrementStoredValue instead, which is the pre-modulation/patching value. But we also
			// have to forget about the timeStretchRatio we calculated above with the call to
			// getPitchAndSpeedParams(), and instead calculate a special version of this with this call to
			// getSpeedParamForNoSyncing(), which is what getPitchAndSpeedParams() itself calls when not in
			// STRETCH mode, which we've already determined we're not in, and crucially pass it the not-patched
			// phaseIncrementStoredValue. This fix was done in September 2020 after bug
			// report from Clyde.
			uint32_t time_stretch_ratio_without_modulation = get_speed_param_for_no_syncing(
			    static_cast<int32_t>(phase_increment_stored_value), port_->neutral_phase_increment());

			// Cool, so now we've got phaseIncrement and timeStretchRatio equivalent values which will indicate
			// our correct play position into the sample regardless of pitch modulation (almost always vibrato).
			raw_samples_late = static_cast<int32_t>(
			    (((static_cast<uint64_t>(port_->pending_samples_late()) * phase_increment_stored_value) >> 24)
			     * time_stretch_ratio_without_modulation)
			    >> 24);
		}

		switch (port_->attempt_late_start(raw_samples_late, num_samples)) {
		case instruments::classic::audio::ports::SamplePlaybackPort::LateStartOutcome::Failure:
			return SourceRenderResult::Unassign;
		case instruments::classic::audio::ports::SamplePlaybackPort::LateStartOutcome::Wait:
			return SourceRenderResult::Skip;
		case instruments::classic::audio::ports::SamplePlaybackPort::LateStartOutcome::Ok:
			break; // it started fine!
		}
	}

	const dsp::fixed::sample_read::LoopType looping_type = port_->looping_type();

	// Read by the reader only when the pitch changes; without a pitch change no interpolation runs.
	int32_t interpolation_buffer_size = dsp::fixed::kInterpolationMaxNumSamples;

	// If pitch adjustment...
	if (phase_increment != dsp::fixed::kMaxSampleValue) {

		// Work out what quality we're going to do that at
		interpolation_buffer_size = port_->interpolation_buffer_size(phase_increment);

		// And if first render, and other conditions met, see if we can use cache.
		// It may seem like it'd be a good idea to try and set this up on note-on, rather than here in the
		// rendering routine, but I tried that and the fact is that it means a bunch of extra computation has to
		// happen to work out pitch and timestretch there as well as here (where it'll be worked out anyway),
		// including checking the result of patching / modulation (and we *do* allow caching where, say,
		// velocity or note is affecting pitch), and stretch-syncing.
		if (!port_->done_first_render_yet() && !try_to_start_mid_note
		    && block.sample.porta_envelope_pos == instruments::classic::audio::backend::kNoPorta) {

			bool use_cache = true;
			// If looping, make sure the loop isn't too short. If so, caching just wouldn't sound good /
			// accurate
			if (looping_type != dsp::fixed::sample_read::LoopType::None) {
				const instruments::classic::audio::ports::SamplePlaybackPort::LoopPoints loop = port_->loop_points();

				int32_t loop_length = loop.end - loop.start;
				loop_length = std::abs(loop_length);
				uint64_t phase_increment_times_time_stretch_ratio =
				    (static_cast<uint64_t>(phase_increment) * time_stretch_ratio) >> 24;
				auto loop_length_cached =
				    static_cast<int32_t>((static_cast<uint64_t>(static_cast<uint32_t>(loop_length)) << 24)
				                         / phase_increment_times_time_stretch_ratio);
				if (loop_length_cached < 2205) {
					use_cache = false; // Limit is 50mS i.e. 20hZ
				}
			}

			// If a changeable source is patched to pitch, don't cache. This scan was hoisted app-side into
			// block.sample.pitch_mod_disallows_cache (it reaches the patch cables + the aftertouch/sidechain source
			// values), so render needn't reach paramManager / the param planes.
			if (block.sample.pitch_mod_disallows_cache) {
				use_cache = false;
			}

			if (use_cache) {
				// Nothing rules the cache out: use it
				bool everything_ok = port_->possibly_set_up_cache(static_cast<int32_t>(phase_increment),
				                                                  static_cast<int32_t>(time_stretch_ratio),
				                                                  block.sample.priority_rating, looping_type);
				if (!everything_ok) {
					return SourceRenderResult::Unassign;
				}
			}
		}
	}

	dsp::Q<31>* render_buffer = osc_buffer;

	if (stereo_unison) [[unlikely]] {
		// TODO: I first wanted to integrate this with voiceSample->render()'s own
		// amplitude control but it is just too complex - multiple copies of
		// the amp logic depending if caching is used or not, timestretching or not,
		// for now settle for "don't pay what you don't use", i e no extra copies/maths
		// if you don't use unison stereo on a sample - bfredl
		// A stereo block: the scratch the voice lends holds one
		deluge::contract::audit(stereo_unison_scratch.size() == 2 * SSI_TX_BUFFER_NUM_SAMPLES);
		render_buffer = stereo_unison_scratch.data();
		std::ranges::fill(stereo_unison_scratch, dsp::Q<31>{});
	}

	// We no longer do caching when there's just time stretching with no pitch adjustment, because the time
	// stretching algorithm is so efficient, playing back the cache is hardly any faster than just doing the
	// time stretching (once perc info has been cached) - and, crucially, creating / writing to the cache in the
	// first place is quite inefficient when time stretching, because when we're not writing to the cache, that
	// allows us to do a special optimization not otherwise available (that is, combining the amplitude
	// increments for the hop crossfades with the overall voice ones, and having multiple crossfading hops write
	// directly to the osc buffer).

	bool still_active = port_->render(render_buffer, num_samples, looping_type, static_cast<int32_t>(phase_increment),
	                                  static_cast<int32_t>(time_stretch_ratio), source_amplitude, amplitude_increment,
	                                  interpolation_buffer_size, block.sample.priority_rating);

	if (stereo_unison) {
		if (num_channels == 2) {
			for (int32_t i = 0; i < num_samples; i++) {
				instruments::classic::audio::backend::add_panned(&osc_buffer[i << 1], render_buffer[i << 1],
				                                                 render_buffer[(i << 1) + 1], amplitude_l, amplitude_r);
			}
		}
		else {
			for (int32_t i = 0; i < num_samples; i++) {
				instruments::classic::audio::backend::add_panned(&osc_buffer[i << 1], render_buffer[i], amplitude_l,
				                                                 amplitude_r);
			}
		}
	}

	if (!still_active) {
		return SourceRenderResult::Unassign;
	}
	return SourceRenderResult::Active;
}

// Sync to the sequence and the pitch/speed modes, each a branch:
// NOLINTNEXTLINE(readability-function-cognitive-complexity)
bool SampleSource::get_pitch_and_speed_params(uint32_t* phase_increment, uint32_t* time_stretch_ratio,
                                              uint32_t* note_length_in_samples) {

	int32_t pitch_adjust_neutral_value = port_->neutral_phase_increment();

	// If syncing...
	if (port_->sequence_sync_length_ticks() != 0u) {

		*time_stretch_ratio = dsp::fixed::kMaxSampleValue;

		// That is, after converted to 44.1kHz
		uint32_t sample_length_in_samples = port_->sample_length_at_system_sample_rate();
		*note_length_in_samples = (port_->time_per_internal_tick_big() * port_->sequence_sync_length_ticks())
		                          >> 32; // No rounding. Should be fine?

		// To stop things getting insane, limit to 32x speed
		if ((sample_length_in_samples >> 5) > *note_length_in_samples) {
			return false;
		}

		// If time stretch, achieve syncing that way
		if (port_->pitch_and_speed_independent()) {
			*time_stretch_ratio = static_cast<uint64_t>(dsp::fixed::kMaxSampleValue)
			                      * static_cast<uint64_t>(sample_length_in_samples) / *note_length_in_samples;

			// And if pitch was manually adjusted too, that's fine - counteract that by adjusting the time-stretch
			// amount more
			if (std::cmp_not_equal(*phase_increment, pitch_adjust_neutral_value)) {
				*time_stretch_ratio =
				    (static_cast<uint64_t>(*time_stretch_ratio) * pitch_adjust_neutral_value) / *phase_increment;
			}

			// Or if no manual pitch adjustment...
			else {

				// If we'd only be time-stretching a tiiiny bit (1/10th of an octave either direction)...
				if (*time_stretch_ratio >= 15653696 && *time_stretch_ratio < 17981375) {

					// And if we're less than 7.8mS out of sync...
					int32_t num_samples_lagging_behind_sync = port_->num_samples_lagging_behind_sync();
					int32_t num_samples_drift = std::abs(num_samples_lagging_behind_sync);

					if (num_samples_drift < (port_->sample_rate() >> 7)) {

						// We can just not time-stretch... for now
						*time_stretch_ratio = dsp::fixed::kMaxSampleValue;
					}
				}
			}
		}

		// Or if pitch-stretch, achieve syncing that way
		else {

			// But first, if pitch was manually adjusted as well, counteract that by adjusting the time-stretch amount
			// more
			bool further_pitch_shifting = std::cmp_not_equal(*phase_increment, pitch_adjust_neutral_value);
			if (further_pitch_shifting) {
				*time_stretch_ratio = stretch_to_undo_pitch(pitch_adjust_neutral_value, *phase_increment);
			}
			*phase_increment = static_cast<uint64_t>(*phase_increment) * static_cast<uint64_t>(sample_length_in_samples)
			                   / *note_length_in_samples;

			// If we're not time stretching / pitch shifting
			if (!further_pitch_shifting) {
				*phase_increment = port_->adjust_pitch_to_correct_drift_from_sync(*phase_increment);
			}
		}
	}

	// Or if no syncing...
	else {

		*time_stretch_ratio =
		    get_speed_param_for_no_syncing(static_cast<int32_t>(*phase_increment), pitch_adjust_neutral_value);
	}

	return true;
}

// This normally only gets called from the getPitchAndSpeedParams() function, above, but occasionally we'll also call it
// from render() when doing a "late start" on a Sample and we need to disregard any pitch modulation, so send this the
// non-modulated phaseIncrement.
uint32_t SampleSource::stretch_to_undo_pitch(int32_t pitch_adjust_neutral_value, uint32_t phase_increment) {
	if (phase_increment != stretch_cache_increment_ || pitch_adjust_neutral_value != stretch_cache_neutral_) {
		stretch_cache_neutral_ = pitch_adjust_neutral_value;
		stretch_cache_increment_ = phase_increment;
		stretch_cache_ratio_ = dsp::fixed::timestretch::ratio_undoing_pitch(
		                           dsp::fixed::sample_read::Increment::from_raw(pitch_adjust_neutral_value),
		                           dsp::fixed::sample_read::Increment::from_raw(phase_increment))
		                           .raw();
	}
	return stretch_cache_ratio_;
}

uint32_t SampleSource::get_speed_param_for_no_syncing(int32_t phase_increment, int32_t pitch_adjust_neutral_value) {

	uint32_t time_stretch_ratio = dsp::fixed::kMaxSampleValue;

	// If pitch and time being treated independently, then achieve this by adjusting stretch to counteract pitch
	if (port_->pitch_and_speed_independent() && phase_increment != pitch_adjust_neutral_value) {
		time_stretch_ratio = stretch_to_undo_pitch(pitch_adjust_neutral_value, static_cast<uint32_t>(phase_increment));
	}

	// And whether or not that was the case, if there's a manual adjustment to time-stretch, apply that now
	if (port_->time_stretch_amount() != 0) {
		time_stretch_ratio = (static_cast<uint64_t>(time_stretch_ratio)
		                      * deluge::synth::kTimeStretchAdjust[port_->time_stretch_amount() + 48])
		                     >> 24;
	}

	return time_stretch_ratio;
}

} // namespace deluge::synth
