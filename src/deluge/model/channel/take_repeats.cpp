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
#include "model/channel/take_repeats.h"

#include "definitions_cxx.hpp"
#include "model/channel/instance_copy.h"
#include "model/clip/instrument_clip.h"
#include "model/output.h"
#include "model/song/song.h"
#include "modulation/params/staged_repeat.h"
#include "playback/playback_handler.h"

namespace deluge::channel {
namespace {
std::atomic<uint32_t> g_late{0};
/// Some take's row may hold a repeat ahead, so a walk that finds the take no longer recording takes it back.
std::atomic<bool> g_held{false};

/// @return Whether @p take records into the arrangement now, from its source (as the automation's repeats judge it,
///         modulation/params/staged_repeat.cpp).
bool recording(const InstrumentClip& take) {
	return playbackHandler.recording == RecordingMode::ARRANGEMENT && take.beingRecordedFromClip != nullptr
	       && take.repeats.source.load(std::memory_order_relaxed) != nullptr;
}

/// @return Whether a row of @p take holds a repeat ahead.
bool holds_repeat(const InstrumentClip& take) {
	for (const NoteRow& row : take.noteRows) {
		if (row.ahead.at.load(std::memory_order_relaxed) != model::AheadRepeat::kNone) {
			return true;
		}
	}
	return false;
}
} // namespace

void top_up_take_repeats(Song& song) {
	if (playbackHandler.recording != RecordingMode::ARRANGEMENT && !g_held.load(std::memory_order_relaxed)) {
		return;
	}
	bool held = false;
	const auto top_up = [&](Clip* clip) {
		if (clip->type != ClipType::INSTRUMENT) {
			return;
		}
		auto& take = static_cast<InstrumentClip&>(*clip);
		InstrumentClip* source = take.repeats.source.load(std::memory_order_acquire);
		if (source != nullptr && recording(take)) {
			modulation::keepNoteRepeatsAhead(song, take, *source);
			held = true;
		}
		else if (holds_repeat(take)) {
			take_back_repeats(take); // a take that stopped: its rows end at their length
		}
	};
	for (Clip* clip : song.live.clips.arrangement_only_clips) {
		top_up(clip);
	}
	for (Clip* clip : pending_made_clips(song)) {
		top_up(clip);
	}
	g_held.store(held, std::memory_order_relaxed);
}

void note_repeat_held() {
	g_held.store(true, std::memory_order_relaxed);
}

void take_back_repeats(InstrumentClip& take) {
	for (NoteRow& row : take.noteRows) {
		row.take_back_repeat();
	}
}

void note_take_repeat_late() {
	g_late.fetch_add(1, std::memory_order_relaxed);
}

uint32_t take_repeats_late() {
	return g_late.load(std::memory_order_relaxed);
}

} // namespace deluge::channel
