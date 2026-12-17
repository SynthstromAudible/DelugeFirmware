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

#include "effects/mod_fx.h"
#include "dsp/core/fixed_point.h"
#include "dsp/core/stereo_sample.h"
#include "dsp/fixed/noise/cong.h"
#include "effects/words.h"

#include <cstdint>
#include <cstring>
#include <span>
#include <utility>

namespace deluge::effects {

ModFx::ModFx(RingAllocator allocator) : allocator_(allocator) {
}

ModFx::~ModFx() {
	if (mono_.state().ring != nullptr) {
		allocator_.release(mono_.state().ring);
	}
}

RingChange ModFx::prepare(ModFxType type) const {
	RingChange change;
	if (!is_ring_type(type) || holds_ring()) {
		return change;
	}
	constexpr std::size_t kBytes = Kernel::kRingFrames * sizeof(dsp::StereoSample);
	void* block = allocator_.allocate(kBytes);
	if (block != nullptr) {
		std::memset(block, 0, kBytes);
		change.acquired = static_cast<dsp::StereoSample*>(block);
	}
	return change;
}

void ModFx::commit(ModFxType type, RingChange& change) {
	if (change.acquired != nullptr) {
		if (holds_ring()) {
			change.released = std::exchange(change.acquired, nullptr);
		}
		else {
			mono_.on<&Kernel::set_ring>(std::exchange(change.acquired, nullptr));
			soft_off_ = false; // prepare zeroed it
		}
	}
	else if (!is_ring_type(type) && holds_ring()) {
		change.released = mono_.state().ring;
		mono_.on<&Kernel::clear_ring>();
	}
}

void ModFx::finish(RingChange& change) {
	if (change.released != nullptr) {
		allocator_.release(std::exchange(change.released, nullptr));
	}
	if (change.acquired != nullptr) {
		allocator_.release(std::exchange(change.acquired, nullptr));
	}
}

void ModFx::render(std::span<dsp::StereoSample> block, const ModFxInputs& in, dsp::Q<27>& post_fx_volume,
                   dsp::fixed::Cong& noise) {
	const bool ring_type = is_ring_type(in.active);
	if (!ring_type) {
		soft_off_ = true;
	}
	else if (soft_off_) {
		mono_.on<&Kernel::zero_ring>();
		soft_off_ = false;
	}
	if (in.sound) {
		frames_without_input_ = 0;
	}
	else if (frames_without_input_ < Kernel::kTailFramesWithFeedback) {
		frames_without_input_ += static_cast<int32_t>(block.size());
	}
	if (in.active == ModFxType::None || in.active == ModFxType::Grain) {
		return;
	}
	const Kernel::Settings settings{
	    .mode = mod_fx_mode(in.active, in.stereo),
	    .rate = in.rate,
	    .depth = in.depth,
	    .offset = in.offset,
	    .feedback = in.feedback,
	};
	if (!settings_ || *settings_ != settings) {
		mono_.configure(settings);
		settings_ = settings;
	}
	// Set while the input is silent too: it is the level of what follows, a delay's repeats among it
	post_fx_volume = Kernel::post_fx_volume(mono_.coefficients(), post_fx_volume);
	if (!in.sound && frames_without_input_ > Kernel::tail_frames(settings.mode)) {
		return; // the tail has rung out
	}
	if (ring_type && !holds_ring()) {
		return;
	}
	mono_.render_block(block, block, noise);
}

void ModFx::tick(int32_t frames, dsp::UQ<32> rate) {
	// The kernel's tick takes the phase increment word.
	mono_.on<&Kernel::tick>(static_cast<uint32_t>(frames), rate.raw());
}

void ModFx::clear_memory() {
	if (soft_off_) {
		mono_.on<&Kernel::clear_phaser>();
		return;
	}
	mono_.on<&Kernel::clear_memory>();
}

} // namespace deluge::effects
