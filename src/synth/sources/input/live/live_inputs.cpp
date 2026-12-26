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
#include "synth/sources/input/live/live_inputs.h"
#include "memory/memory_allocator_interface.h" // allocMaxSpeed / delugeDealloc (the thin allocator seam)
#include "synth/types/osc_type.h"

import std;
import deluge.dsp.core;
import deluge.dsp.fixed.pitch_shift;

namespace deluge::synth {

namespace {
/// @brief A new history of @p channel, or nullptr if there is no memory for it.
template <typename Frame>
[[nodiscard]] dsp::fixed::pitch_shift::LiveInput<Frame>* make(dsp::fixed::pitch_shift::InputChannel channel) {
	void* memory = allocMaxSpeed(sizeof(dsp::fixed::pitch_shift::LiveInput<Frame>));
	if (memory == nullptr) {
		return nullptr;
	}
	// NOLINTNEXTLINE(cppcoreguidelines-owning-memory): the store frees it
	return new (memory) dsp::fixed::pitch_shift::LiveInput<Frame>(channel);
}

template <typename Frame>
void release(dsp::fixed::pitch_shift::LiveInput<Frame>* input) {
	if (input != nullptr) {
		std::destroy_at(input);
		delugeDealloc(input);
	}
}

/// @brief The channel of the mono history @p type reads, if it reads one.
[[nodiscard]] std::optional<dsp::fixed::pitch_shift::InputChannel> mono_channel(OscType type) {
	switch (type) {
	case OscType::InputL:
	case OscType::InputStereo:
		return dsp::fixed::pitch_shift::InputChannel::Left;
	case OscType::InputR:
		return dsp::fixed::pitch_shift::InputChannel::Right;
	default:
		return std::nullopt;
	}
}
} // namespace

LiveInputStore::~LiveInputStore() {
	release(inputs_.mono);
	release(inputs_.stereo);
}

LiveInputStore LiveInputStore::for_type(OscType type) {
	LiveInputStore store;
	if (const auto channel = mono_channel(type)) {
		store.inputs_.mono = make<dsp::Q<31>>(*channel);
	}
	if (type == OscType::InputStereo) {
		store.inputs_.stereo = make<dsp::StereoSample>(dsp::fixed::pitch_shift::InputChannel::Stereo);
	}
	return store;
}

bool LiveInputStore::holds_for(OscType type) const {
	const auto channel = mono_channel(type);
	const bool mono_held =
	    channel ? inputs_.mono != nullptr && inputs_.mono->channel() == *channel : inputs_.mono == nullptr;
	const bool stereo_held = (type == OscType::InputStereo) == (inputs_.stereo != nullptr);
	return mono_held && stereo_held;
}

void LiveInputStore::swap(LiveInputStore& other) noexcept {
	std::swap(inputs_.mono, other.inputs_.mono);
	std::swap(inputs_.stereo, other.inputs_.stereo);
}

} // namespace deluge::synth
