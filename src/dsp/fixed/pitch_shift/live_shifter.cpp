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

module deluge.dsp.fixed.pitch_shift;

import std.compat;
import deluge.dsp.core;
import deluge.dsp.drivers;
import deluge.dsp.fixed.interpolation;
import deluge.dsp.fixed.noise;

namespace deluge::dsp::fixed::pitch_shift {

template <typename Frame>
LivePitchShifter<Frame>::LivePitchShifter(int32_t phase_increment) : scheduler_(phase_increment) {
}

template <typename Frame>
int32_t LivePitchShifter<Frame>::render(dsp::Q<31>* output_buffer, int32_t num_samples, int32_t phase_increment,
                                        dsp::Q<31> amplitude, dsp::Q<31> amplitude_increment,
                                        int32_t interpolation_buffer_size, const InputRing& ring,
                                        LiveInput<Frame>* input, dsp::fixed::Cong& noise) {
	if (input == nullptr) {
		return 0; // The oscillator has no history of this frame: nothing to read
	}
	input->ingest(num_samples, ring);
	const History& history = input->history();
	const int32_t which_kernel = dsp::fixed::WindowedSincKernel::variant_for(phase_increment);
	configure(heads_.newer, history, phase_increment, which_kernel, interpolation_buffer_size);
	configure(heads_.older, history, phase_increment, which_kernel, interpolation_buffer_size);
	if (!placed_) {
		// The first block: the newer head starts direct at the block's own first frame, so it plays the input as it
		// arrives until the first hop, with no onset entry noted (quirk Q9)
		heads_.newer.template on<&Kernel::begin_hop>(
		    typename Kernel::Hop{.cursor = history.now() - num_samples, .kind = HeadKind::DIRECT});
		placed_ = true;
	}

	scheduler_.begin_block({.length = num_samples,
	                        .phase_increment = phase_increment,
	                        .amplitude = amplitude,
	                        .amplitude_step = amplitude_increment},
	                       history);
	int32_t done = 0;
	while (const auto segment = scheduler_.next(history, heads_, noise)) {
		const std::span<Frame> frames = frames_of(output_buffer + (done * Kernel::kChannels), segment->length);
		// A hop may have changed a head's kind since the block began
		configure(heads_.newer, history, phase_increment, which_kernel, interpolation_buffer_size);
		heads_.newer.template on<&Kernel::start_segment>(segment->newer, segment->newer_step);
		heads_.newer.render_block(frames, frames);
		if (segment->older_sounding) {
			configure(heads_.older, history, phase_increment, which_kernel, interpolation_buffer_size);
			heads_.older.template on<&Kernel::start_segment>(segment->older, segment->older_step);
			heads_.older.render_block(frames, frames);
		}
		done += segment->length;
	}
	return scheduler_.hops();
}

template <typename Frame>
std::span<Frame> LivePitchShifter<Frame>::frames_of(dsp::Q<31>* output_buffer, int32_t num_samples) {
	if constexpr (std::is_same_v<Frame, dsp::StereoSample>) {
		return dsp::as_frames(std::span<dsp::Q<31>>{output_buffer, static_cast<std::size_t>(num_samples) * 2});
	}
	else {
		return {output_buffer, static_cast<std::size_t>(num_samples)};
	}
}

template <typename Frame>
void LivePitchShifter<Frame>::configure(dsp::Mono<Kernel>& head, const History& history, int32_t phase_increment,
                                        int32_t which_kernel, int32_t interpolation_buffer_size) {
	head.configure({.history = &history,
	                .phase_increment = static_cast<uint32_t>(phase_increment),
	                .kernel_variant = which_kernel,
	                .kind = head.state().kind,
	                .linear = interpolation_buffer_size <= 2});
}

template class LivePitchShifter<dsp::Q<31>>;
template class LivePitchShifter<dsp::StereoSample>;
} // namespace deluge::dsp::fixed::pitch_shift
