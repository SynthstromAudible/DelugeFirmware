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

#include "effects/reverb.h"
#include "dsp/core/fixed_point.h"
#include "dsp/core/stereo_sample.h"
#include "dsp/fixed/dynamics/duck_gain.h"
#include "effects/state.h"
#include "effects/words.h"
#include <cstddef>
#include <cstdint>
#include <span>

namespace deluge::effects {

Reverb::Reverb() {
	zero_freeverb();
	freeverb_.configure({.room_size = settings_.room_size, .damping = settings_.damping, .width = settings_.width});
	freeverb_.on<&Freeverb::set_memory>(memory_.freeverb);
}

void Reverb::begin_change() {
	rebuilding_ = true;
	requested_.reset();
}

void Reverb::prepare(ReverbModel model) {
	prepared_ = model;
	reset_model(model);
	// The render configures again at its first block: a publish that lands while this runs (the audio tier's, in a
	// launch-time song swap) is never lost to the configure in reset_model.
	settings_dirty_ = true;
}

void Reverb::reset_model(ReverbModel model) {
	if (model == ReverbModel::Freeverb) {
		zero_freeverb();
		freeverb_.reset();
		freeverb_.on<&Freeverb::set_memory>(memory_.freeverb);
	}
	else {
		zero_plate();
		plate_.reset();
		plate_.on<&Plate::set_memory>(memory_.plate);
	}
	configure(model);
	if (model != ReverbModel::Freeverb) {
		plate_.on<&Plate::start>();
	}
}

void Reverb::zero_freeverb() {
	// Assigning each element through the member starts its lifetime as the union's active member.
	for (std::size_t i = 0; i < Freeverb::kMemoryWords; ++i) {
		memory_.freeverb[i] = dsp::Q<31>{};
	}
}

void Reverb::zero_plate() {
	// As zero_freeverb.
	for (std::size_t i = 0; i < Plate::kMemoryFloats; ++i) {
		memory_.plate[i] = 0.f;
	}
}

void Reverb::clear() {
	if (rebuilding_) {
		return;
	}
	// No change is under way, and none starts while the render runs (begin_change is inside an excluded section), so
	// the model's memory and state are the render's alone. prepared_ is not written: the interaction tier reads it
	// (model()) without excluding the render.
	reset_model(model_);
}

void Reverb::commit() {
	model_ = prepared_;
	rebuilding_ = false;
}

void Reverb::publish(const Settings& settings) {
	settings_ = settings;
	settings_dirty_ = true;
}

void Reverb::configure(ReverbModel model) {
	if (model == ReverbModel::Freeverb) {
		freeverb_.configure({.room_size = settings_.room_size, .damping = settings_.damping, .width = settings_.width});
	}
	else {
		plate_.configure({.mode = model == ReverbModel::Digital ? Plate::Mode::DIGITAL : Plate::Mode::MUTABLE,
		                  .room_size = settings_.room_size,
		                  .damping = settings_.damping,
		                  .width = settings_.width,
		                  .hpf = settings_.hpf,
		                  .lpf = settings_.lpf});
	}
	settings_dirty_ = false;
}

void Reverb::render(std::span<dsp::StereoSample> block, std::span<const dsp::Q<31>> send, dsp::Q<31> pan_l,
                    dsp::Q<31> pan_r) {
	if (rebuilding_) {
		return; // a model change is under way: the render adds no reverb until commit
	}
	if (settings_dirty_) {
		configure(model_);
	}
	switch (model_) {
	case ReverbModel::Freeverb:
		freeverb_.on<&Freeverb::set_send>(send.data(), pan_l, pan_r);
		freeverb_.render_block(block, block);
		break;
	case ReverbModel::Mutable:
	case ReverbModel::Digital:
		plate_.on<&Plate::set_send>(send.data(), pan_l, pan_r);
		plate_.render_block(block, block);
		break;
	}
}

dsp::Q<31> Reverb::return_level(uint32_t frames, dsp::Q<31> hit, const SidechainState& state, uint32_t tick_inverse) {
	if (return_duck_.depth == dsp::Q<29>{}) {
		// The duck gain's neutral word, 2^29, is the unducked return level, read as the Q31 volume the engine applies
		return dsp::reinterpret_bits<dsp::Q<31>>(dsp::fixed::kDuckGainNeutral);
	}
	// The level at the return's scale is read as Q31
	return dsp::Q<31>::from_raw(return_sidechain_.level<dsp::fixed::DuckScale::REVERB_RETURN>({
	    .frames = frames,
	    .hit = hit,
	    .shape = return_duck_.shape,
	    .depth = return_duck_.depth,
	    .state = state,
	    .tick_inverse = tick_inverse,
	}));
}

} // namespace deluge::effects
