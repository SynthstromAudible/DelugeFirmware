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

module;

#include "plugin/memory_service.h"
#include "plugin/types/placement.h"

module deluge.instruments.classic.audio.ports;

import std;
import deluge.dsp.core;
import deluge.dsp.fixed.pitch_shift;
import deluge.instruments.classic.types;

namespace deluge::instruments::classic::audio::ports {

using dsp::ChannelSelect;
using dsp::fixed::pitch_shift::LiveInput;

namespace {
/// @brief A new history of @p channels, or nullptr if there is no memory for it.
template <typename Frame>
[[nodiscard]] LiveInput<Frame>* make(plugin::MemoryService& memory, ChannelSelect channels) {
	void* block = memory.allocate(sizeof(LiveInput<Frame>), alignof(LiveInput<Frame>), plugin::Placement::Fast);
	if (block == nullptr) {
		return nullptr;
	}
	// NOLINTNEXTLINE(cppcoreguidelines-owning-memory): the store frees it
	return new (block) LiveInput<Frame>(channels);
}

template <typename Frame>
void release(plugin::MemoryService& memory, LiveInput<Frame>* input) {
	if (input != nullptr) {
		std::destroy_at(input);
		memory.free(input);
	}
}

/// @brief The channel of the mono history @p type reads, if it reads one.
[[nodiscard]] std::optional<ChannelSelect> mono_channel(instruments::classic::types::OscType type) {
	switch (type) {
	case instruments::classic::types::OscType::InputL:
	case instruments::classic::types::OscType::InputStereo:
		return ChannelSelect::Left;
	case instruments::classic::types::OscType::InputR:
		return ChannelSelect::Right;
	default:
		return std::nullopt;
	}
}
} // namespace

LiveInputStore::~LiveInputStore() {
	if (memory_ == nullptr) {
		return; // a default or moved-from store holds no history
	}
	release(*memory_, inputs_.mono);
	release(*memory_, inputs_.stereo);
}

LiveInputStore LiveInputStore::for_type(instruments::classic::types::OscType type, plugin::MemoryService& memory) {
	LiveInputStore store;
	store.memory_ = &memory;
	if (const auto channel = mono_channel(type)) {
		store.inputs_.mono = make<dsp::Q<31>>(memory, *channel);
	}
	if (type == instruments::classic::types::OscType::InputStereo) {
		store.inputs_.stereo = make<dsp::StereoSample>(memory, ChannelSelect::Both);
	}
	if (mono_channel(type)) {
		store.inputs_.memory = &memory;
		store.inputs_.shifters = memory.pool(kShifterBytes, kShifterAlign);
	}
	return store;
}

bool LiveInputStore::holds_for(instruments::classic::types::OscType type) const {
	const auto channel = mono_channel(type);
	const bool mono_held =
	    channel ? inputs_.mono != nullptr && inputs_.mono->channels() == *channel : inputs_.mono == nullptr;
	const bool stereo_held = (type == instruments::classic::types::OscType::InputStereo) == (inputs_.stereo != nullptr);
	const bool pool_held = !channel || static_cast<bool>(inputs_.shifters);
	return mono_held && stereo_held && pool_held;
}

void LiveInputStore::swap(LiveInputStore& other) noexcept {
	std::swap(inputs_, other.inputs_);
	std::swap(memory_, other.memory_);
}

} // namespace deluge::instruments::classic::audio::ports
