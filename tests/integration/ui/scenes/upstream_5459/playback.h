#pragma once

/// @file
/// @brief Playback on the scene rig for #5459's playback rows: the transport's ticks and each block's automation
///        interpolated as the render interpolates it, the rig's clock kept with it.

#include "definitions_cxx.hpp"
#include "libdeluge/system.h"
#include "model/drum/drum.h"
#include "model/instrument/kit.h"
#include "model/note/row_publication.h"
#include "model/project_bridge/topology_bridge.h"
#include "model/song/song.h"
#include "modulation/params/lane_publication.h"
#include "playback/mode/arrangement.h"
#include "playback/mode/playback_mode.h"
#include "playback/playback_handler.h"
#include "ports/automation_facts.h"
#include "processing/audio_output.h"
#include "processing/engines/audio_engine.h"
#include "processing/players/player_block.h"
#include "processing/sound/sound_drum.h"
#include "processing/sound/sound_instrument.h"
#include "support/transport_ticks.h"
#include <algorithm>
#include <cstdint>

#include "upstream_5459/main_editor.h"

namespace deluge::ui::test::upstream_5459 {

/// @brief Each block's automation interpolated as the output's render interpolates it: a synth's
///        (`SoundInstrument::renderOutput`), a kit's and its sound drums' (`Kit::renderOutput`,
///        `renderGlobalEffectable`), an audio clip's (`AudioOutput::renderOutput`) or, in the arrangement, the song's
///        (`Song::renderAudio`). A MIDI or CV clip's automation moves only on its ticks. The host rig renders no audio,
///        so this steps it, as `main`'s `Playback::tickSamples` does.
inline void interpolate(uint32_t samples) {
	if (!playbackHandler.isEitherClockActive() || playbackHandler.ticksLeftInCountIn) {
		return;
	}
	const auto n = static_cast<int32_t>(samples);
	if (currentPlaybackMode == &arrangement) {
		currentSong->track_player().tick_samples(n);
		return;
	}
	Clip* const clip = getCurrentClip();
	Output* const output = clip != nullptr ? clip->output : nullptr;
	if (output == nullptr) {
		return;
	}
	switch (output->type) {
	case OutputType::SYNTH: {
		auto* const synth = static_cast<SoundInstrument*>(output);
		synth->player().tick_samples(n);
		synth->active_sets().tick_samples(n);
		break;
	}
	case OutputType::KIT: {
		auto* const kit = static_cast<Kit*>(output);
		kit->active_sets().tick_samples(n);
		for (NoteRow& row : static_cast<InstrumentClip*>(clip)->noteRows) {
			if (row.drum != nullptr && row.drum->type == DrumType::SOUND) {
				static_cast<SoundDrum*>(row.drum)->player().tick_samples(n);
			}
		}
		kit->track_player().tick_samples(n);
		break;
	}
	case OutputType::AUDIO:
		static_cast<AudioOutput*>(output)->track_player().tick_samples(n);
		break;
	default:
		break;
	}
}

/// @brief Playback as `main`'s `Playback` plays it: started by the first call, then on a millisecond's samples a block,
///        each block's due ticks actioned and its automation interpolated, until the ticks asked for have passed. The
///        rig's clock moves with it, so the next frame does not set the sample clock back.
class Playback {
public:
	explicit Playback(RootRun& run) : run_(run) {}

	/// @brief Played on until @p ticks more clip ticks have passed since the last call or the clock's last move (0
	///        starts playback).
	void play_ticks(int64_t ticks) {
		start();
		play_to(std::max(played_to_, playbackHandler.getActualSwungTickCount()) + ticks);
	}

	/// @brief Played on until clip tick @p tick since playback started has passed (`main`'s rows count from the start).
	void play_to(int64_t tick) {
		const uint32_t from = AudioEngine::audioSampleTimer;
		start();
		// The ticks the rig's own frames let fall due (a settle moves the clock, but actions no tick), actioned now.
		block(1);
		played_to_ = tick;
		for (int32_t n = 0; n < 1'000'000 && playbackHandler.getActualSwungTickCount() < played_to_; ++n) {
			block(kBlock);
		}
		run_.at_ms += (AudioEngine::audioSampleTimer - from + kBlock - 1) / kBlock;
	}

private:
	static constexpr uint32_t kBlock = 44; // a millisecond's samples, as the rig's clock counts them

	void start() {
		if (!playbackHandler.isEitherClockActive()) {
			run_.rig.play();
			played_to_ = 0;
		}
	}

	static void block(uint32_t samples) {
		// The jobs' end, as the app loop's service ends them, and the render's take of the batch they hand over: the
		// shell's passes this drives run no service
		deluge::modulation::publishDirtyLanes(true);
		deluge::bridge::refresh_topology_if_dirty();
		currentSong->live.rows.settle(*currentSong);
		// The block this tier plays in the render's place, the render held: the clips it reaches play their rows as
		// the render would (processing/players/row_player.h)
		const AudioExcludedSection held;
		run_transport_ticks_until(AudioEngine::audioSampleTimer + samples);
		players::playBlock(*currentSong);
		interpolate(samples);
	}

	RootRun& run_;
	int64_t played_to_ = 0;
};

/// @brief The value a lane plays now, as a knob position (`main`'s `editor.now()`).
inline int32_t playing_now() {
	return deluge::ports::automation_facts().followed_knob(Shown::lane().address).value_or(-999) + 64;
}

/// @brief Playback stopped, as the play button stops it.
inline void stop(RootRun& run) {
	playbackHandler.endPlayback();
	run.settle();
}

} // namespace deluge::ui::test::upstream_5459
