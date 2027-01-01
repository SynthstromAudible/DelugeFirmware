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
#include "modulation/params/param_value.h"
#include <algorithm>
#include <array>
#include <bitset>
#include <new>
#include <span>

namespace {
// MIDI input waiting for a song's write to finish (Output::SongWrite), allocated when the first arrives. A controller
// swept throughout a long write sends a few hundred messages; past this many, later ones are dropped and reported.
constexpr int32_t kMaxWaitingInputs = 1024;
// What was decided as each message arrived, kept with it: the clips its handlers reached and which of those recorded
// it then, and whether MIDI Follow took it for an echo of its feedback. Once the song is written the message is
// handled again as it would have been then, whatever has changed since, e.g. a count-in ending or the echo's time
// running out.
struct HeldInput {
	Output::SongWrite::WaitingInput message;
	// Where its clips start, and how many: kMaxMessageClips at most.
	uint16_t first_clip;
	uint8_t num_clips;
	bool feedback_echo;
};
// 12 bytes on the firmware, as its pointers are 32 bits wide.
static_assert(sizeof(void*) != 4 || sizeof(HeldInput) == 12);
struct HeldInputs {
	std::array<HeldInput, kMaxWaitingInputs> inputs;
	// Every held message's clips, one run after another in the messages' order, and which of them have had its edits
	// made: recorded as it arrived, or made before the clip recorded a later message.
	std::array<TimelineCounter const*, kMaxWaitingInputs> clips;
	std::bitset<kMaxWaitingInputs> made;
	// Baselines changed by held edits made as their clips began recording, with the values they had when the write
	// began, which the song is written with, and the clip each was made for, which recorded against the new one.
	struct KeptBaseline {
		const int32_t* preset;
		int32_t before;
		TimelineCounter const* recorded;
	};
	std::array<KeptBaseline, 32> kept;
};
HeldInputs* held = nullptr;
int32_t num_held = 0;
int32_t num_clips = 0;
int32_t num_kept = 0;
bool held_overflowed = false;
// The song written, which isn't a clip.
Song const* held_song = nullptr;

// The message being handled: the clips its handlers reach, which of them record it, and MIDI Follow's verdict. Its
// handlers reach a clip of each output at most. Past this many clips, a message which an edit waits for is dropped
// and reported, as one is once the held messages fill.
constexpr int32_t kMaxMessageClips = 16;
std::array<TimelineCounter const*, kMaxMessageClips> message_clips;
std::bitset<kMaxMessageClips> message_recorded;
int32_t num_message_clips = 0;
bool message_overflowed = false;
bool feedback_echo = false;

// The message being handled again, and the one clip it's handled for if it's handled before that clip records a later
// message.
HeldInput const* replayed = nullptr;
TimelineCounter const* replayed_only = nullptr;

// Whether timelineCounter is clip, or the take arrangement recording made of clip in recording it.
PLACE_SDRAM_TEXT bool isOrIsTakeOf(TimelineCounter const* timelineCounter, TimelineCounter const* clip) {
	return timelineCounter == clip
	       || (timelineCounter != nullptr && timelineCounter != held_song && clip != held_song
	           && static_cast<Clip const*>(timelineCounter)->beingRecordedFromClip == clip);
}
} // namespace

PLACE_SDRAM_TEXT Output::SongWrite::SongWrite(Song* song) {
	writing_song = song;
	held_song = song;
	num_held = 0;
	num_clips = 0;
	num_kept = 0;
	held_overflowed = false;
}

// NOLINTNEXTLINE(bugprone-exception-escape)
PLACE_SDRAM_TEXT Output::SongWrite::~SongWrite() {
	writing_song = nullptr;
	num_kept = 0;
	// Handled in the order received, as each was as it arrived. The save screen is still the current UI, so the
	// action logger is told (replaying()) to take their undo records all the same.
	for (int32_t i = 0; i < num_held; ++i) {
		replay(i, nullptr);
	}
	num_held = 0;
	num_clips = 0;
	if (held != nullptr) {
		delugeDealloc(held);
		held = nullptr;
	}
	held_song = nullptr;
	if (held_overflowed) {
		display->displayError(Error::INSUFFICIENT_RAM);
	}
}

PLACE_SDRAM_TEXT void Output::SongWrite::replay(int32_t index, TimelineCounter const* only) {
	bool was_replaying = replaying_;
	HeldInput const* outer = replayed;
	TimelineCounter const* outer_only = replayed_only;
	replaying_ = true;
	replayed = &held->inputs[index];
	replayed_only = only;
	replayParameterInput(replayed->message);
	replaying_ = was_replaying;
	replayed = outer;
	replayed_only = outer_only;
}

PLACE_SDRAM_TEXT void Output::SongWrite::makeHeldEditsFor(TimelineCounter const* timelineCounter) {
	if (held == nullptr) {
		return;
	}
	for (int32_t i = 0; i < num_held; ++i) {
		const HeldInput& input = held->inputs[i];
		for (int32_t c = input.first_clip; c < input.first_clip + input.num_clips; ++c) {
			if (held->clips[c] == timelineCounter && !held->made[c]) {
				replay(i, timelineCounter);
				held->made[c] = true;
			}
		}
	}
}

PLACE_SDRAM_TEXT bool Output::SongWrite::keepBaselineBeforeChange(const int32_t* preset) {
	if (!replaying_ || replayed_only == nullptr || !writing()) {
		return false;
	}
	std::span kept(held->kept.data(), num_kept);
	if (std::ranges::any_of(kept, [&](const auto& entry) { return entry.preset == preset; })) {
		// Changed already: the write still saves the value it had when it began.
		return true;
	}
	if (num_kept == static_cast<int32_t>(held->kept.size())) {
		return false;
	}
	held->kept[num_kept++] = {.preset = preset, .before = *preset, .recorded = replayed_only};
	return true;
}

PLACE_SDRAM_TEXT int32_t Output::SongWrite::baselineToSave(const int32_t* preset) {
	for (const auto& entry : std::span(held != nullptr ? held->kept.data() : nullptr, num_kept)) {
		if (entry.preset == preset) {
			return entry.before;
		}
	}
	return *preset;
}

PLACE_SDRAM_TEXT int64_t Output::SongWrite::clipValueToSave(const ClipParamValue& clip) {
	const int32_t* preset = clip.getPresetBinding();
	for (const auto& entry : std::span(held != nullptr ? held->kept.data() : nullptr, num_kept)) {
		if (entry.preset == preset && !isOrIsTakeOf(writing_clip, entry.recorded)) {
			return int64_t{entry.before} + clip.getOffset();
		}
	}
	return clip.getUnclampedValue();
}

PLACE_SDRAM_TEXT void Output::SongWrite::addArrangementOnlyClip(Song* song, Clip* clip) {
	if (writing_song != song) {
		song->arrangementOnlyClips.insertClipAtIndex(clip, 0);
		return;
	}
	// It goes last, taking the index after those of the Clips which are written, as ones with no instance take none.
	int32_t num_existing = song->arrangementOnlyClips.getNumElements();
	uint32_t index = 0;
	for (int32_t c = 0; c < num_existing; ++c) {
		if (song->arrangementOnlyClips.getClipAtIndex(c)->indexForSaving != Clip::kNotSaved) {
			++index;
		}
	}
	if (song->arrangementOnlyClips.insertClipAtIndex(clip, num_existing) == Error::NONE) {
		clip->indexForSaving = index;
	}
}

PLACE_SDRAM_TEXT bool Output::SongWrite::waitForParameterInput(TimelineCounter const* timelineCounter) {
	if (replaying_) {
		if (replayed_only != nullptr && timelineCounter != replayed_only) {
			return true;
		}
		// An edit made as the message arrived, or before its clip recorded a later message, isn't made again.
		for (int32_t c = replayed->first_clip; c < replayed->first_clip + replayed->num_clips; ++c) {
			if (held->made[c] && isOrIsTakeOf(timelineCounter, held->clips[c])) {
				return true;
			}
		}
		return false;
	}
	if (!writing()) {
		return false;
	}
	bool records = ParamCollection::recordsAutomation(timelineCounter);
	if (records) {
		// Edits which waited for this clip, e.g. during a count-in, are made first, as they were before this one.
		makeHeldEditsFor(timelineCounter);
	}
	std::span clips_now(message_clips.data(), num_message_clips);
	if (std::ranges::find(clips_now, timelineCounter) == clips_now.end()) {
		if (num_message_clips == kMaxMessageClips) {
			message_overflowed = true;
		}
		else {
			message_recorded[num_message_clips] = records;
			message_clips[num_message_clips++] = timelineCounter;
		}
	}
	if (records) {
		return false;
	}
	wanted_ = true;
	return true;
}

PLACE_SDRAM_TEXT bool Output::SongWrite::feedbackEchoAsReceived(bool echo_now) {
	if (replaying_) {
		return replayed->feedback_echo;
	}
	if (handling_input_ && writing()) {
		feedback_echo = feedback_echo || echo_now;
	}
	return echo_now;
}

PLACE_SDRAM_TEXT void Output::SongWrite::beginInput() {
	wanted_ = false;
	handling_input_ = true;
	num_message_clips = 0;
	message_overflowed = false;
	feedback_echo = false;
}

PLACE_SDRAM_TEXT void Output::SongWrite::endInput(const WaitingInput& input) {
	handling_input_ = false;
	if (!wanted_ || !writing()) {
		return;
	}
	wanted_ = false;
	if (held == nullptr) {
		void* memory = GeneralMemoryAllocator::get().allocLowSpeed(sizeof(HeldInputs));
		held = memory != nullptr ? new (memory) HeldInputs{} : nullptr;
	}
	if (held == nullptr || num_held == kMaxWaitingInputs || message_overflowed
	    || num_clips + num_message_clips > kMaxWaitingInputs) {
		held_overflowed = true;
		return;
	}
	for (int32_t c = 0; c < num_message_clips; ++c) {
		held->clips[num_clips + c] = message_clips[c];
		held->made[num_clips + c] = message_recorded[c];
	}
	num_clips += num_message_clips;
	held->inputs[num_held++] = {.message = input,
	                            .first_clip = static_cast<uint16_t>(num_clips - num_message_clips),
	                            .num_clips = static_cast<uint8_t>(num_message_clips),
	                            .feedback_echo = feedback_echo};
}
