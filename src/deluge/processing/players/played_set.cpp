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

#include "processing/players/played_set.h"
#include "board_config.h" // PLACE_SDRAM_TEXT: thread-mode work
#include "modulation/automation/auto_param.h"
#include "modulation/params/param_collection.h"
#include <algorithm>

namespace deluge::players {

void PlayedSetCore::bind(const PublishedSource& source, std::span<const int32_t> keys, const Position& at,
                         std::span<const bool> float_slots) {
	source_ = source;
	count_ = static_cast<int32_t>(std::min(keys.size(), slots_.size()));
	automated_ = 0;
	ticks_til_next_ = 0; // a new bind steps at the next advance: early is harmless, late is not
	for (int32_t s = 0; s < count_; s++) {
		PlayedSlot& slot = slots_[s];
		slot.key = keys[s];
		slot.float_interpolation = !float_slots.empty() && float_slots[s];
		derive(slot, at);
	}
	generation_ = source_.generation();
}

void PlayedSetCore::follow(const Position& /*at*/) {
	if (!source_.bound() || source_.generation() == generation_) {
		return;
	}
	generation_ = source_.generation();
	for (PlayedSlot& slot : slots_.first(static_cast<std::size_t>(count_))) {
		const project::LaneView lane = source_.lane(slot.key);
		const bool was_automated = slot.lane_size != 0;
		automated_ += (lane.empty() ? 0 : 1) - (was_automated ? 1 : 0);
		if (lane.empty()) {
			slot.lane_data = nullptr;
			slot.lane_size = 0;
			const int32_t base = source_.base(slot.key);
			const int32_t before = slot.state.value;
			if (was_automated) {
				// Its nodes gone, it plays its base: no interpolation, no override over nodes it no longer has
				slot.state.value = base;
				slot.state.stop_interpolating();
				slot.state.overriding = 0;
			}
			else if (base != slot.base) {
				slot.state.value = base; // a new base; a value played over the old one (a TEMPORARY) stays
			}
			slot.base = base;
			report(static_cast<int32_t>(&slot - slots_.data()), before);
		}
		else if (lane.nodes.data() != slot.lane_data || lane.size() != slot.lane_size) {
			slot.lane_data = lane.nodes.data();
			slot.lane_size = lane.size();
		}
	}
}

void PlayedSetCore::follow_bases() {
	if (!source_.bound() || source_.generation() == generation_) {
		return;
	}
	for (PlayedSlot& slot : slots_.first(static_cast<std::size_t>(count_))) {
		if (slot.lane_size != 0) {
			continue;
		}
		const int32_t base = source_.base(slot.key);
		if (base != slot.base) {
			const int32_t before = slot.state.value;
			slot.state.value = base; // a new base; a value played over the old one (a TEMPORARY) stays
			slot.base = base;
			report(static_cast<int32_t>(&slot - slots_.data()), before);
		}
	}
}

void PlayedSetCore::copy_cursors(std::span<int32_t> keys, std::span<lane_play::PlayState> states) const {
	for (int32_t s = 0; s < count_; s++) {
		keys[s] = slots_[s].key;
		states[s] = slots_[s].state;
	}
}

int32_t PlayedSetCore::keep_from(std::span<const int32_t> keys, std::span<const lane_play::PlayState> states) {
	int32_t changed = 0;
	for (PlayedSlot& slot : slots_.first(static_cast<std::size_t>(count_))) {
		for (std::size_t o = 0; o < keys.size(); o++) {
			if (keys[o] == slot.key) {
				changed += slot.state.value != states[o].value ? 1 : 0;
				slot.state = states[o];
				mark_moving(static_cast<int32_t>(&slot - slots_.data()));
				slot.stale = false;
				break;
			}
		}
	}
	return changed;
}

int32_t PlayedSetCore::slot_of(int32_t key) const {
	if (key >= 0 && key < count_ && slots_[key].key == key) {
		return key; // a param set's slots are its params
	}
	for (int32_t s = 0; s < count_; s++) {
		if (slots_[s].key == key) {
			return s;
		}
	}
	return -1;
}

void PlayedSetCore::recount_automation() {
	if (!source_.bound() || !source_.reads_model()) {
		return;
	}
	automated_ = 0;
	for (PlayedSlot& slot : slots_.first(static_cast<std::size_t>(count_))) {
		const project::LaneView lane = source_.lane(slot.key);
		slot.lane_data = lane.empty() ? nullptr : lane.nodes.data();
		slot.lane_size = lane.size();
		automated_ += lane.empty() ? 0 : 1;
	}
}

bool PlayedSetCore::interpolating_low() const {
	if (interpolating_flag_ >= 0) {
		return interpolating_flag_ != 0;
	}
	for (const PlayedSlot& slot : slots_.first(static_cast<std::size_t>(std::min(count_, 32)))) {
		if (slot.state.interpolating()) {
			return true;
		}
	}
	return false;
}

template <class Tick>
void PlayedSetCore::tick_moving(Tick tick) {
	for (std::size_t w = 0; w < moving_.size(); w++) {
		uint32_t bits = moving_[w];
		while (bits != 0u) {
			const int32_t bit = __builtin_ctz(bits);
			bits &= bits - 1;
			const auto s = static_cast<int32_t>(w * 32) + bit;
			lane_play::PlayState& state = slots_[s].state;
			if (s >= count_ || !state.interpolating()) {
				moving_[w] &= ~(1u << bit); // still: no tick looks at it until it may move again
				continue;
			}
			const int32_t before = state.value;
			tick(state);
			report(s, before);
		}
	}
}

namespace {
/// The manager's cursor of lane @p key of @p source's collection, to write (a released set's hand-back; host poison).
AutoParam* manager_cursor(const PublishedSource& source, int32_t key) {
	return const_cast<AutoParam*>(source.collection()->cursorFor(key));
}
} // namespace

#ifdef DELUGE_HOST

void PlayedSetCore::poison_cursors() const {
	if (!source_.bound()) {
		return;
	}
	for (const PlayedSlot& slot : slots_.first(static_cast<std::size_t>(count_))) {
		if (source_.base_held(slot.key)) {
			if (AutoParam* cursor = manager_cursor(source_, slot.key)) {
				if (cursor->play_state().value != kPoison) {
					slot.unpoisoned = cursor->play_state().value; // what a device's cursor holds (an interaction write)
					slot.poisoned = true;
				}
				cursor->setPlayed(kPoison);
			}
		}
	}
}

#endif

void PlayedSetCore::adopt_cursors() {
	if (!source_.bound()) {
		return;
	}
	for (PlayedSlot& slot : slots_.first(static_cast<std::size_t>(count_))) {
		if (const AutoParam* cursor = source_.collection()->cursorFor(slot.key)) {
			slot.state = cursor->play_state();
#ifdef DELUGE_HOST
			if (slot.poisoned && slot.state.value == kPoison) {
				slot.state.value = slot.unpoisoned; // the poison is host instrumentation: the device's cursor held this
			}
#endif
		}
	}
}

void PlayedSetCore::return_cursors() const {
	if (!source_.bound()) {
		return;
	}
	for (const PlayedSlot& slot : slots_.first(static_cast<std::size_t>(count_))) {
		if (AutoParam* cursor = manager_cursor(source_, slot.key)) {
			cursor->setPlayState(slot.state);
		}
	}
}

#ifdef DELUGE_HOST

void PlayedSetCore::restore_cursors() const {
	if (!source_.bound()) {
		return;
	}
	for (const PlayedSlot& slot : slots_.first(static_cast<std::size_t>(count_))) {
		if (slot.poisoned) {
			if (AutoParam* cursor = manager_cursor(source_, slot.key);
			    cursor != nullptr && cursor->play_state().value == kPoison) {
				cursor->setPlayed(slot.unpoisoned);
			}
			slot.poisoned = false;
		}
	}
}

#endif

void PlayedSetCore::reverse_interpolations() {
	tick_moving([](lane_play::PlayState& state) { lane_play::reverse_interpolation(state); });
}

void PlayedSetCore::tick_samples(int32_t samples, int32_t time_per_tick_inverse) {
	tick_moving(
	    [&](lane_play::PlayState& state) { (void)lane_play::tick_samples(state, samples, time_per_tick_inverse); });
}

void PlayedSetCore::tick_ticks(int32_t ticks) {
	tick_moving([&](lane_play::PlayState& state) { (void)lane_play::tick_ticks(state, ticks); });
}

void PlayedSetCore::derive(PlayedSlot& slot, const Position& at) {
	const project::LaneView lane = source_.lane(slot.key);
	slot.lane_data = lane.empty() ? nullptr : lane.nodes.data();
	slot.lane_size = lane.size();
	slot.stale = !lane.empty();
	slot.base = source_.base(slot.key);
	automated_ += lane.empty() ? 0 : 1;
	if (lane.empty()) {
		slot.state = lane_play::PlayState{.value = slot.base};
		return;
	}
	(void)lane_play::seek(lane, slot.state, play_context(at, slot.float_interpolation));
	mark_moving(static_cast<int32_t>(&slot - slots_.data()));
}

} // namespace deluge::players
