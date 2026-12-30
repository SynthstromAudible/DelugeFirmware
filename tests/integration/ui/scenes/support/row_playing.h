#pragma once

/// @file
/// @brief A song played block by block as the render plays it, each block taking the waiting row batch first, and the
///        notes its MIDI out sent: the rig of the row publication and row player specs.

#include "libdeluge/system.h"
#include "memory/heaps.h"
#include "model/clip/instrument_clip.h"
#include "model/model_stack.h"
#include "model/note/note_row.h"
#include "model/note/row_publication.h"
#include "model/song/song.h"
#include "playback/playback_handler.h"
#include "processing/engines/audio_engine.h"
#include "processing/players/clip_player.h"
#include "processing/players/row_player.h"
#include "project/lane_write_scope.h"
#include "project/note.h"
#include "support/card_access.h"
#include "support/current_song.h"
#include "support/midi_out_tap.h"
#include "support/song_fixture.h"

#include <cstddef>
#include <cstdint>
#include <sstream>
#include <string>

namespace deluge::ui::scenes::spec::row_playing {

/// @return @p clip's row for @p y, made if it has none.
inline NoteRow* row_of(SongFixture& f, InstrumentClip& clip, int32_t y) {
	alignas(ModelStackWithTimelineCounter) char memory[MODEL_STACK_MAX_SIZE];
	ModelStackWithTimelineCounter* stack = setupModelStackWithTimelineCounter(memory, f.song, &clip);
	return clip.getOrCreateNoteRowForYNote(y, stack)->getNoteRow();
}

/// @return @p row's player in @p clip, made where it has none, for a spec to write as a held edit does.
inline deluge::players::RowPlayer& player_of(InstrumentClip& clip, const NoteRow& row) {
	const AudioExcludedSection held;
	return *deluge::players::row_player_to_write(clip, row);
}

/// Adds a note at @p pos to @p row, @p length ticks long, as a user's edit no step holds.
inline void add_note(NoteRow& row, int32_t pos, int32_t length = 6) {
	const deluge::project::LaneWriteScope scope{deluge::project::LaneWrite::Unrecorded};
	if (const auto at = row.write_notes().insert_sorted(pos)) {
		row.write_notes()[static_cast<std::size_t>(*at)] =
		    deluge::project::new_note(pos, length, static_cast<uint8_t>(90));
	}
}

/// The block a render window runs.
inline constexpr std::size_t kWindowFrames = 128;

/// @brief @p f's song playing on the internal clock from its start for the scope, stopped on exit.
struct Playing {
	QuietAudio quiet;
	explicit Playing(SongFixture& f) {
		deluge::test::make_current(f.song);
		playbackHandler.playbackState = 0;
		playbackHandler.recording = RecordingMode::OFF;
		AudioEngine::audioSampleTimer = 10 * 44100;
		playbackHandler.timeNextTimerTickBig = 0;
		playbackHandler.timeLastTimerTickBig = 0;
		playbackHandler.lastTimerTickActioned = 0;
		playbackHandler.nextTimerTickScheduled = 0;
		playbackHandler.setupPlaybackUsingInternalClock({.allow_count_in = false});
		midi_out::clear();
	}
	Playing(const Playing&) = delete;
	Playing& operator=(const Playing&) = delete;
	~Playing() { playbackHandler.endPlayback(); }
};

/// @brief Renders windows, each taking the waiting batch first as the render does, until the clock has actioned
///        @p tick.
inline void play_until(int64_t tick) {
	for (int32_t i = 0; i < 1 << 20 && playbackHandler.getActualSwungTickCount() < tick; ++i) {
		AudioEngine::audioSampleTimer += kWindowFrames;
		deluge::memory::noteRenderBlock(true);
		currentSong->live.rows.take(*currentSong);
		std::size_t frames = kWindowFrames;
		AudioEngine::tickSongFinalizeWindows(frames);
		deluge::memory::noteRenderBlock(false);
	}
}

/// How many note-ons and note-offs the MIDI out sent for one pitch.
struct NotesSent {
	int32_t ons{0};
	int32_t offs{0};
	bool operator==(const NotesSent&) const = default;
};

/// @return The note-ons and note-offs (a note-off, or a note-on at velocity 0) the MIDI out sent since the last call
///         (taking them all), @p pitch's alone.
inline NotesSent notes_sent(int32_t pitch) {
	std::istringstream bytes{midi_out::take()};
	NotesSent sent;
	std::string status;
	while (bytes >> status) {
		if (status.size() != 2 || (status[0] != '9' && status[0] != '8')) {
			continue;
		}
		std::string key;
		std::string velocity;
		if (!(bytes >> key >> velocity) || std::stoi(key, nullptr, 16) != pitch) {
			continue;
		}
		if (status[0] == '9' && std::stoi(velocity, nullptr, 16) != 0) {
			sent.ons++;
		}
		else {
			sent.offs++;
		}
	}
	return sent;
}

/// @return How many note-ons the MIDI out sent since the last call (taking them all), @p pitch's alone.
inline int32_t note_ons_sent(int32_t pitch) {
	return notes_sent(pitch).ons;
}

/// The end of a service pass: the changed rows handed over.
inline bool end_pass(SongFixture& f) {
	return f.song->live.rows.publish(*f.song);
}

/// The start of a render window: the waiting batch taken.
inline void start_window(SongFixture& f) {
	deluge::memory::noteRenderBlock(true);
	f.song->live.rows.take(*f.song);
	deluge::memory::noteRenderBlock(false);
}

/// Starts from a song whose rows are all published and taken.
inline void settled(SongFixture& f) {
	f.song->live.rows.settle(*f.song);
}

} // namespace deluge::ui::scenes::spec::row_playing
