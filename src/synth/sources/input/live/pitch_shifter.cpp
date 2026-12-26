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

#include "synth/sources/input/live/pitch_shifter.h"

#include "memory/memory_allocator_interface.h" // allocMaxSpeed / delugeDealloc (the thin allocator seam)
#include "synth/sources/input/live/live_inputs.h"

import std.compat;
import deluge.dsp.core;
import deluge.dsp.fixed.noise;
import deluge.dsp.fixed.pitch_shift;

namespace deluge::synth {

namespace {
using MonoShifter = dsp::fixed::pitch_shift::LivePitchShifter<dsp::Q<31>>;
using StereoShifter = dsp::fixed::pitch_shift::LivePitchShifter<dsp::StereoSample>;
} // namespace

bool PitchShifter::create(dsp::fixed::pitch_shift::InputChannel channel, int32_t phase_increment) {
	destroy();
	stereo_ = channel == dsp::fixed::pitch_shift::InputChannel::Stereo;
	void* memory = allocMaxSpeed(stereo_ ? sizeof(StereoShifter) : sizeof(MonoShifter));
	if (memory == nullptr) {
		return false;
	}
	// Placed in the allocator's block, which destroy frees
	if (stereo_) {
		new (memory) StereoShifter(phase_increment); // NOLINT(cppcoreguidelines-owning-memory)
	}
	else {
		new (memory) MonoShifter(phase_increment); // NOLINT(cppcoreguidelines-owning-memory)
	}
	block_ = memory;
	return true;
}

void PitchShifter::destroy() {
	if (block_ == nullptr) {
		return;
	}
	if (stereo_) {
		std::destroy_at(static_cast<StereoShifter*>(block_));
	}
	else {
		std::destroy_at(static_cast<MonoShifter*>(block_));
	}
	delugeDealloc(block_);
	block_ = nullptr;
}

int32_t PitchShifter::render(dsp::Q<31>* output_buffer, int32_t num_samples, int32_t phase_increment,
                             dsp::Q<31> amplitude, dsp::Q<31> amplitude_increment, int32_t interpolation_buffer_size,
                             const dsp::fixed::pitch_shift::InputRing& ring, const LiveInputs& inputs,
                             dsp::fixed::Cong& noise) {
	if (stereo_) {
		return static_cast<StereoShifter*>(block_)->render(output_buffer, num_samples, phase_increment, amplitude,
		                                                   amplitude_increment, interpolation_buffer_size, ring,
		                                                   inputs.of<dsp::StereoSample>(), noise);
	}
	return static_cast<MonoShifter*>(block_)->render(output_buffer, num_samples, phase_increment, amplitude,
	                                                 amplitude_increment, interpolation_buffer_size, ring,
	                                                 inputs.of<dsp::Q<31>>(), noise);
}

bool PitchShifter::may_be_removed_without_click() const {
	if (stereo_) {
		return static_cast<const StereoShifter*>(block_)->may_be_removed_without_click();
	}
	return static_cast<const MonoShifter*>(block_)->may_be_removed_without_click();
}

} // namespace deluge::synth
