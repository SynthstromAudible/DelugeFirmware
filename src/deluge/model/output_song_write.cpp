/*
 * Copyright © 2026 Sean Ditny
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

// MIDI input held while a song is written (Output::SongWrite), and handled once it's written.
#include "definitions_cxx.hpp"
#include "hid/display/display.h"
#include "memory/general_memory_allocator.h"
#include "model/clip/clip.h"
#include "model/output.h"
#include "model/song/song.h"
#include "modulation/params/param_collection.h"
#include <span>

namespace {
// MIDI input waiting for a song's write to finish (Output::SongWrite), allocated when the first arrives. A controller
// swept throughout a long write sends a few hundred messages; past this many, later ones are dropped and reported.
constexpr int32_t kMaxWaitingInputs = 1024;
Output::SongWrite::WaitingInput* waiting_inputs = nullptr;
int32_t num_waiting_inputs = 0;
bool waiting_inputs_overflowed = false;
} // namespace

PLACE_SDRAM_TEXT Output::SongWrite::SongWrite(Song* song) {
	writing_song = song;
	num_waiting_inputs = 0;
	waiting_inputs_overflowed = false;
}

// NOLINTNEXTLINE(bugprone-exception-escape)
PLACE_SDRAM_TEXT Output::SongWrite::~SongWrite() {
	writing_song = nullptr;
	// Handled in the order received, as if each had just arrived. The save screen is still the current UI, so the
	// action logger is told (replaying()) to take their undo records all the same.
	replaying_ = true;
	for (const WaitingInput& input : std::span(waiting_inputs, num_waiting_inputs)) {
		replayParameterInput(input);
	}
	replaying_ = false;
	num_waiting_inputs = 0;
	if (waiting_inputs != nullptr) {
		delugeDealloc(waiting_inputs);
		waiting_inputs = nullptr;
	}
	if (waiting_inputs_overflowed) {
		display->displayError(Error::INSUFFICIENT_RAM);
	}
}

PLACE_SDRAM_TEXT void Output::SongWrite::addArrangementOnlyClip(Song* song, Clip* clip) {
	int32_t index = (writing_song == song) ? song->arrangementOnlyClips.getNumElements() : 0;
	if (song->arrangementOnlyClips.insertClipAtIndex(clip, index) == Error::NONE) {
		clip->indexForSaving = index;
	}
}

PLACE_SDRAM_TEXT bool Output::SongWrite::waitForParameterInput(TimelineCounter const* timelineCounter) {
	if (replaying_) {
		// A message is replayed to every destination, but one which records handled it as it arrived.
		return ParamCollection::recordsAutomation(timelineCounter);
	}
	if (!writing() || ParamCollection::recordsAutomation(timelineCounter)) {
		return false;
	}
	wanted_ = true;
	return true;
}

PLACE_SDRAM_TEXT void Output::SongWrite::beginInput() {
	wanted_ = false;
	handling_input_ = true;
}

PLACE_SDRAM_TEXT void Output::SongWrite::endInput(const WaitingInput& input) {
	handling_input_ = false;
	if (!wanted_ || !writing()) {
		return;
	}
	wanted_ = false;
	if (waiting_inputs == nullptr) {
		waiting_inputs = static_cast<WaitingInput*>(
		    GeneralMemoryAllocator::get().allocLowSpeed(sizeof(WaitingInput) * kMaxWaitingInputs));
	}
	if (waiting_inputs == nullptr || num_waiting_inputs == kMaxWaitingInputs) {
		waiting_inputs_overflowed = true;
		return;
	}
	waiting_inputs[num_waiting_inputs++] = input;
}
