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

#include "project/mapping_table.h"
#include "project/shared.h"

import std.compat;

namespace deluge::project {

namespace {

constexpr uint8_t kPitchBend = 128;

bool is_output_param(const MappingTarget& target, uint32_t output_id) {
	const auto* param = std::get_if<OwnerParamTarget>(&target);
	return param != nullptr && param->owner.kind == ControlsAddress::Kind::OUTPUT && param->owner.id == output_id;
}

bool belongs_to_output(const MappingTarget& target, uint32_t output_id) {
	const auto* input = std::get_if<TrackInputTarget>(&target);
	return is_output_param(target, output_id) || (input != nullptr && input->output_id == output_id);
}

bool belongs_to_drum(const MappingTarget& target, uint32_t drum_id) {
	if (const auto* param = std::get_if<OwnerParamTarget>(&target)) {
		return param->owner.kind == ControlsAddress::Kind::DRUM && param->owner.id == drum_id;
	}
	if (const auto* mute = std::get_if<DrumMuteTarget>(&target)) {
		return mute->drum_id == drum_id;
	}
	if (const auto* lane = std::get_if<LaneInputTarget>(&target)) {
		return lane->drum_id == drum_id;
	}
	return false;
}

bool is_param_of(const MappingTarget& target, ControlsAddress owner) {
	const auto* param = std::get_if<OwnerParamTarget>(&target);
	return param != nullptr && param->owner == owner;
}

} // namespace

void MappingTable::restore(Mapping mapping, const Noted& by) {
	Entries& entries = *entries_.write(by);
	entries.push_back(std::move(mapping));
}

void MappingTable::restore_version(Shared<Entries> entries, const Noted& by) {
	entries_.restore(entries ? std::move(entries) : Shared<Entries>::make(), by);
}

bool MappingTable::holds(const Mapping& mapping) const {
	Mapping learned = mapping;
	const bool is_param = std::holds_alternative<OwnerParamTarget>(learned.target);
	if (is_param) {
		learned.relative = learned.source.note_or_cc != kPitchBend;
	}
	const Entries& entries = list();
	const auto same = std::ranges::find_if(entries, [&](const Mapping& entry) {
		return entry.target == learned.target && (!is_param || entry.source == learned.source);
	});
	return same != entries.end() && *same == learned;
}

Mapping& MappingTable::learn(Mapping mapping, const Noted& by) {
	Entries& entries = *entries_.write(by);
	const bool is_param = std::holds_alternative<OwnerParamTarget>(mapping.target);
	if (is_param) {
		mapping.relative = mapping.source.note_or_cc != kPitchBend;
	}
	auto same = std::ranges::find_if(entries, [&](const Mapping& entry) {
		return entry.target == mapping.target && (!is_param || entry.source == mapping.source);
	});
	if (same != entries.end()) {
		*same = std::move(mapping);
		return *same;
	}
	return entries.emplace_back(std::move(mapping));
}

Mapping& MappingTable::relearn(const MidiCommand& old_source, Mapping mapping, const Noted& by) {
	Entries& entries = *entries_.write(by);
	auto old = std::ranges::find_if(
	    entries, [&](const Mapping& entry) { return entry.target == mapping.target && entry.source == old_source; });
	if (old == entries.end() || !std::holds_alternative<OwnerParamTarget>(mapping.target)) {
		return learn(std::move(mapping), by);
	}
	mapping.relative = mapping.source.note_or_cc != kPitchBend;
	*old = std::move(mapping);
	// A knob it now equals would move the param twice per message, and a reload keeps one: keep the earlier place.
	const auto equal = std::ranges::find_if(entries, [&](const Mapping& entry) {
		return &entry != &*old && entry.target == old->target && entry.source == old->source;
	});
	if (equal == entries.end()) {
		return *old;
	}
	if (equal > old) {
		entries.erase(equal);
		return *old;
	}
	*equal = std::move(*old);
	entries.erase(old);
	return *equal;
}

size_t MappingTable::unlearn(const MappingTarget& target, const Noted& by) {
	if (find(target) == nullptr) {
		return 0; // nothing to remove: the record is left as it is
	}
	Entries& entries = *entries_.write(by);
	return std::erase_if(entries, [&](const Mapping& entry) { return entry.target == target; });
}

const MappingTable::Entries& MappingTable::list() const {
	static const Entries none;
	const Entries* entries = entries_.get();
	return entries != nullptr ? *entries : none;
}

const Mapping* MappingTable::find(const MappingTarget& target) const {
	const Entries& entries = list();
	auto found = std::ranges::find_if(entries, [&](const Mapping& entry) { return entry.target == target; });
	return found == entries.end() ? nullptr : &*found;
}

void MappingTable::retarget_output(uint32_t from, uint32_t to, const Noted& by) {
	if (from == to) {
		return;
	}
	Entries& entries = *entries_.write(by);
	forget_output(to, by);
	for (Mapping& entry : entries) {
		if (is_output_param(entry.target, from)) {
			std::get<OwnerParamTarget>(entry.target).owner.id = to;
		}
		else if (auto* input = std::get_if<TrackInputTarget>(&entry.target);
		         input != nullptr && input->output_id == from) {
			input->output_id = to;
		}
	}
}

void MappingTable::copy_params(uint32_t from, uint32_t to, const Noted& by) {
	if (from == to) {
		return;
	}
	Entries& entries = *entries_.write(by);
	std::erase_if(entries, [&](const Mapping& entry) { return is_output_param(entry.target, to); });
	const size_t count = entries.size();
	for (size_t i = 0; i < count; i++) {
		if (is_output_param(entries[i].target, from)) {
			Mapping copy = entries[i];
			std::get<OwnerParamTarget>(copy.target).owner.id = to;
			entries.push_back(std::move(copy));
		}
	}
}

void MappingTable::copy_clip_mute(uint32_t from, uint32_t to, const Noted& by) {
	if (from == to) {
		return;
	}
	const Mapping* source = find(ClipMuteTarget{from});
	if (source == nullptr) {
		unlearn(ClipMuteTarget{to}, by);
		return;
	}
	Mapping copy = *source;
	copy.target = ClipMuteTarget{to};
	learn(std::move(copy), by);
}

void MappingTable::set_params(ControlsAddress owner, std::span<const Mapping> knobs, const Noted& by) {
	Entries& entries = *entries_.write(by);
	const auto first =
	    std::ranges::find_if(entries, [&](const Mapping& entry) { return is_param_of(entry.target, owner); });
	const auto at = static_cast<size_t>(first - entries.begin());
	std::erase_if(entries, [&](const Mapping& entry) { return is_param_of(entry.target, owner); });
	entries.insert(entries.begin() + static_cast<std::ptrdiff_t>(at), knobs.begin(), knobs.end());
}

std::vector<Mapping> MappingTable::params_of(ControlsAddress owner) const {
	const Entries& entries = list();
	std::vector<Mapping> knobs;
	for (const Mapping& entry : entries) {
		if (is_param_of(entry.target, owner)) {
			knobs.push_back(entry);
		}
	}
	return knobs;
}

void MappingTable::set_relative(size_t index, bool relative, const Noted& by) {
	Entries& entries = *entries_.write(by);
	if (index < entries.size() && std::holds_alternative<OwnerParamTarget>(entries[index].target)) {
		entries[index].relative = relative;
	}
}

void MappingTable::forget_clip(uint32_t clip_id, const Noted& by) {
	unlearn(ClipMuteTarget{clip_id}, by);
}

void MappingTable::forget_drum(uint32_t drum_id, const Noted& by) {
	Entries& entries = *entries_.write(by);
	std::erase_if(entries, [&](const Mapping& entry) { return belongs_to_drum(entry.target, drum_id); });
}

void MappingTable::forget_output(uint32_t output_id, const Noted& by) {
	Entries& entries = *entries_.write(by);
	std::erase_if(entries, [&](const Mapping& entry) { return belongs_to_output(entry.target, output_id); });
}

} // namespace deluge::project
