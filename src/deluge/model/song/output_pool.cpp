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

#include "model/song/output_pool.h"

#include "definitions_cxx.hpp"
#include "libdeluge/system.h"
#include "memory/general_memory_allocator.h"
#include "model/drum/gate_drum.h"
#include "model/drum/midi_drum.h"
#include "model/instrument/cv_instrument.h"
#include "model/instrument/kit.h"
#include "model/instrument/midi_instrument.h"
#include "model/song/song.h"
#include "processing/audio_output.h"
#include "processing/engines/audio_engine.h"
#include "processing/sound/sound_drum.h"
#include "processing/sound/sound_instrument.h"
#include "project/lane_write_scope.h"
#include "project/topology/ids.h"

#include <strings.h>

import std.compat;

namespace deluge::model {

namespace {

/// @return @p output's track id, or nullopt for an output with no id.
[[nodiscard]] std::optional<project::TrackId> track_id(const Output& output) {
	const std::optional<uint32_t> id = output.id();
	return id ? std::optional{project::TrackId{*id}} : std::nullopt;
}

/// @brief Destroys @p output and frees its memory; it is on no list.
void destroy(Output& output) {
	void* memory = dynamic_cast<void*>(&output);
	output.~Output();
	delugeDealloc(memory);
}

} // namespace

OutputChain::iterator& OutputChain::iterator::operator++() noexcept {
	at_ = at_->next;
	return *this;
}

void OutputPool::park(::Song& song, Output& output) {
	output.prepareForHibernationOrDeletion();
	{
		AudioExcludedSection section; // the render walks the chain: see noteOutputListEdit()
		noteOutputListEdit(&song);
		output.next = first_;
		first_ = &output;
	}
	output.setActiveClip(nullptr); // Just be sure!
	output.inValidState = false;
}

void OutputPool::unlink(::Song& song, Output& output) {
	Output** at = &first_;
	while (*at != &output) {
		at = &(*at)->next;
	}
	AudioExcludedSection section; // the render walks the chain: see noteOutputListEdit()
	noteOutputListEdit(&song);
	*at = output.next;
}

Output* OutputPool::unpark(::Song& song, Output& output) {
	if (const auto at = std::ranges::find(handed_in_, &output); at != handed_in_.end()) {
		handed_in_.erase(at);
		return &output;
	}
	if (!is_parked(output)) {
		return nullptr;
	}
	unlink(song, output);
	return &output;
}

Output* OutputPool::find(project::TrackId id) const {
	for (Output* output : handed_in_) {
		if (track_id(*output) == id) {
			return output;
		}
	}
	for (Output* output : parked()) {
		if (track_id(*output) == id) {
			return output;
		}
	}
	return nullptr;
}

void OutputPool::hand_in(Output& output) {
	if (!std::ranges::contains(handed_in_, &output)) {
		handed_in_.push_back(&output);
	}
}

void OutputPool::park_handed_in(::Song& song) {
	while (!handed_in_.empty()) {
		Output& output = *handed_in_.back();
		handed_in_.pop_back();
		song.clearRecordingFromReferencesTo(&output); // off the list: no audio track records from it
		park(song, output);
	}
}

bool OutputPool::is_parked(const Output& output) const {
	return std::ranges::contains(parked(), &output);
}

bool OutputPool::has(const Output& output) const {
	return std::ranges::contains(handed_in_, &output) || is_parked(output);
}

bool OutputPool::held(const Output& output) const {
	const std::optional<project::TrackId> id = track_id(output);
	return id && std::ranges::contains(holds_, *id, &std::pair<project::TrackId, int32_t>::first);
}

void OutputPool::keep_spare_midi(MIDIInstrument& instrument) {
	if (spare_midi_ != nullptr) {
		destroy(*spare_midi_);
	}
	spare_midi_ = &instrument;
}

MIDIInstrument* OutputPool::take_spare_midi(int32_t channel, int32_t suffix) {
	MIDIInstrument* taken = std::exchange(spare_midi_, nullptr);
	if (taken != nullptr) {
		taken->setActiveClip(nullptr, PgmChangeSend::NEVER); // Not really necessary?
		taken->inValidState = false;
		taken->setChannel(channel);
		taken->setChannelSuffix(suffix);
	}
	return taken;
}

void OutputPool::hold(std::span<const project::TrackId> ids) {
	holds_.reserve(holds_.size() + ids.size()); // the one allocation: past it, nothing throws
	for (const project::TrackId id : ids) {
		const auto at = std::ranges::find(holds_, id, &std::pair<project::TrackId, int32_t>::first);
		if (at != holds_.end()) {
			at->second++;
		}
		else {
			holds_.emplace_back(id, 1);
		}
	}
}

void OutputPool::release(::Song& song, project::TrackId id) {
	const auto at = std::ranges::find(holds_, id, &std::pair<project::TrackId, int32_t>::first);
	if (at == holds_.end() || --at->second > 0) {
		return;
	}
	holds_.erase(at);
	// One still handed in is parked at its operation's end, and settled when next no step holds it
	if (Output* output = find(id); output != nullptr && is_parked(*output)) {
		settle(song, *output);
	}
}

void OutputPool::settle(::Song& song, Output& output) {
	const bool instrument = output.type != OutputType::AUDIO && output.type != OutputType::CV;
	if (instrument && static_cast<const Instrument&>(output).editedByUser) {
		if (output.type == OutputType::MIDI_OUT) {
			unlink(song, output);
			keep_spare_midi(static_cast<MIDIInstrument&>(output));
		}
		return; // an edited synth or kit stays for the browser to wake
	}
	const project::LaneWriteScope lifetime{project::LaneWrite::Load}; // the records follow an output the pool lets go
	unlink(song, output);
	song.deleteOutput(&output);
}

void OutputPool::let_go_unheld_unparkable(::Song& song) {
	std::vector<Output*> unheld;
	for (Output* output : parked()) {
		if (!held(*output)) {
			unheld.push_back(output);
		}
	}
	for (Output* output : unheld) {
		settle(song, *output);
	}
}

void OutputPool::let_go_named(::Song& song, OutputType type, const char* name) {
	for (Output* output : wakeable()) {
		if (output->type == type && strcasecmp(name, output->name.c_str()) == 0) {
			const project::LaneWriteScope lifetime{project::LaneWrite::Load}; // the records follow the output let go
			unlink(song, *output);
			song.deleteOutput(output);
			return;
		}
	}
}

void OutputPool::let_go_all(::Song& song) {
	const project::LaneWriteScope lifetime{project::LaneWrite::Load}; // the records follow the outputs the song lets go
	for (Output* output : std::exchange(handed_in_, {})) {
		song.clearRecordingFromReferencesTo(output);
		destroy(*output);
	}
	while (first_ != nullptr) {
		AudioEngine::logAction("s6");
		Output& output = *first_;
		{
			AudioExcludedSection section; // the render walks the chain: see noteOutputListEdit()
			noteOutputListEdit(&song);
			first_ = output.next;
		}
		song.clearRecordingFromReferencesTo(&output); // it is unlinked, so this visits only outputs still alive
		destroy(output);
	}
	if (spare_midi_ != nullptr) {
		destroy(*std::exchange(spare_midi_, nullptr));
	}
	holds_.clear();
}

std::size_t OutputPool::memory_bytes(project::TrackId id) const noexcept {
	const Output* output = find(id);
	if (output == nullptr) {
		return 0;
	}
	switch (output->type) {
	case OutputType::SYNTH: {
		const auto& synth = static_cast<const SoundInstrument&>(*output);
		return sizeof(SoundInstrument) + static_cast<const Sound&>(synth).state().heap_bytes();
	}
	case OutputType::KIT: {
		std::size_t bytes = sizeof(Kit);
		for (const Drum* drum : static_cast<const Kit&>(*output).pool().unordered()) {
			switch (drum->type) {
			case DrumType::SOUND:
				bytes += sizeof(SoundDrum) + static_cast<const SoundDrum&>(*drum).state().heap_bytes();
				break;
			case DrumType::MIDI:
				bytes += sizeof(MIDIDrum);
				break;
			case DrumType::GATE:
				bytes += sizeof(GateDrum);
				break;
			}
		}
		return bytes;
	}
	case OutputType::MIDI_OUT:
		return sizeof(MIDIInstrument);
	case OutputType::CV:
		return sizeof(CVInstrument);
	case OutputType::AUDIO:
		return sizeof(AudioOutput);
	default:
		return 0;
	}
}

} // namespace deluge::model
