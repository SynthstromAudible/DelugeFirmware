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

#include "effects/granular.h"
#include "effects/mod_fx.h"
#include "effects/words.h"
#include "plugin/memory_service.h"
#include "plugin/types/placement.h"
import std.compat;
import deluge.dsp.core;
import deluge.base.contract;
import deluge.dsp.fixed.noise;

namespace deluge::effects {

void Granular::destroy_state(plugin::MemoryService& memory, void* state) {
	std::destroy_at(static_cast<Mono*>(state));
	memory.free(state);
}

void Granular::idle(Kernel::State& state) {
	state.wraps_to_shutdown = -1;
}

Granular::Granular(plugin::MemoryService& memory, EnterGrain enter) : memory_(memory), enter_(enter) {
}

Granular::~Granular() {
	if (ring_ != nullptr) {
		memory_.free(ring_);
	}
	if (mono_ != nullptr) {
		destroy_state(memory_, mono_);
	}
}

GranularBlockChange Granular::prepare(ModFxType type) const {
	GranularBlockChange change;
	if (type != ModFxType::Grain) {
		return change;
	}
	if (mono_ == nullptr) {
		void* state = memory_.allocate(sizeof(Mono), std::max(alignof(Mono), kRingAlign), plugin::Placement::Large);
		if (state == nullptr) {
			return change;
		}
		change.acquired_state = new (state) Mono;
	}
	if (ring_ == nullptr) {
		constexpr std::size_t kBytes = Kernel::kRingFrames * sizeof(dsp::StereoSample);
		void* ring = memory_.allocate(kBytes, kRingAlign, plugin::Placement::Large);
		if (ring != nullptr) {
			change.acquired_ring = ring;
		}
	}
	return change;
}

void Granular::commit(ModFxType type, GranularBlockChange& change) {
	if (change.acquired_state != nullptr && mono_ == nullptr) {
		mono_ = static_cast<Mono*>(std::exchange(change.acquired_state, nullptr));
		if (enter_ == EnterGrain::Keep) {
			mono_->on<&Granular::idle>();
		}
	}
	if (change.acquired_ring != nullptr) {
		if (ring_ != nullptr || mono_ == nullptr) {
			change.released_ring = std::exchange(change.acquired_ring, nullptr);
		}
		else {
			ring_ = static_cast<dsp::StereoSample*>(std::exchange(change.acquired_ring, nullptr));
			mono_->on<&Kernel::set_ring>(ring_);
			if (enter_ == EnterGrain::Clear) {
				mono_->on<&Kernel::clear>();
			}
		}
	}
	else if (type != ModFxType::Grain && ring_ != nullptr) {
		mono_->on<&Kernel::restart>();
		mono_->on<&Kernel::clear_ring>();
		change.released_ring = std::exchange(ring_, nullptr);
	}
}

void Granular::finish(GranularBlockChange& change) {
	if (change.released_ring != nullptr) {
		memory_.free(std::exchange(change.released_ring, nullptr));
	}
	if (change.acquired_ring != nullptr) {
		memory_.free(std::exchange(change.acquired_ring, nullptr));
	}
	if (change.acquired_state != nullptr) {
		destroy_state(memory_, std::exchange(change.acquired_state, nullptr));
	}
}

void Granular::render(std::span<dsp::StereoSample> block, const GranularInputs& in, dsp::Q<27>& post_fx_volume,
                      std::span<dsp::Q<31>> reverb_send, dsp::fixed::Cong& noise) {
	// Checked where audits run; elsewhere the @pre is the caller's to keep.
	deluge::contract::audit(reverb_send.size() >= block.size());
	if (mono_ == nullptr || ring_ == nullptr) {
		return;
	}
	Mono& mono = *mono_;
	if (in.sound || wraps_to_shutdown()) {
		if (in.sound) {
			mono.on<&Kernel::arm_shutdown>();
		}
		mono.configure({.rate = in.rate, .mix = in.mix, .density = in.density, .randomness = in.randomness});
		post_fx_volume = Kernel::post_fx_volume(post_fx_volume);
		mono.on<&Kernel::set_send>(reverb_send.data(), in.send_amount);
		mono.render_block(block, block, noise);
		if (!wraps_to_shutdown()) {
			mono.on<&Kernel::restart>();
		}
	}
	mono.on<&Kernel::note_full>();
}

void Granular::clear() {
	if (mono_ != nullptr) {
		mono_->on<&Kernel::clear>();
	}
}

void Granular::start_skipping_rendering() {
	if (mono_ != nullptr) {
		mono_->on<&Kernel::restart>();
	}
}

int32_t Granular::samples_to_shutdown() const {
	return mono_ == nullptr ? 0 : mono_->state().wraps_to_shutdown * Kernel::kRingFrames;
}

std::optional<uint32_t> Granular::wraps_to_shutdown() const {
	// The kernel holds -1 (any negative) while idle.
	if (mono_ == nullptr || mono_->state().wraps_to_shutdown < 0) {
		return std::nullopt;
	}
	return static_cast<uint32_t>(mono_->state().wraps_to_shutdown);
}

const Granular::Kernel::State* Granular::state() const {
	return mono_ == nullptr ? nullptr : &mono_->state();
}

} // namespace deluge::effects
