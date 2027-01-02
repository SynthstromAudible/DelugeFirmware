// Playback moved on by the tests as the audio engine moves it, once a test has started it on the internal clock
// (PlaybackHandler::setupPlaybackUsingInternalClock()).
#pragma once
#include "playback/playback_handler.h"
#include "processing/engines/audio_engine.h"
#include <algorithm>
#include <cstdint>

namespace clock_ticks {
// The instruments' tempo (Instruments).
constexpr uint32_t kSamplesPerTick = 2205;

// Plays on for some ticks of the song's tempo, as the audio engine does: each of the clock's ticks actioned as it falls
// due (AudioEngine::tickSongFinalizeWindows(), which the tests don't build).
inline void play(int32_t ticks) {
	const uint32_t end = AudioEngine::audioSampleTimer + (static_cast<uint32_t>(ticks) * kSamplesPerTick);
	while (true) {
		auto next = static_cast<uint32_t>(playbackHandler.timeNextTimerTickBig >> 32);
		bool swung = false;
		if (playbackHandler.swungTickScheduled
		    && static_cast<int32_t>(playbackHandler.scheduledSwungTickTime - next) < 0) {
			next = playbackHandler.scheduledSwungTickTime;
			swung = true;
		}
		if (static_cast<int32_t>(next - AudioEngine::audioSampleTimer) <= 0) {
			if (swung) {
				playbackHandler.actionSwungTick();
				playbackHandler.scheduleSwungTick();
			}
			else {
				playbackHandler.actionTimerTick();
			}
			continue;
		}
		if (static_cast<int32_t>(end - AudioEngine::audioSampleTimer) <= 0) {
			break;
		}
		AudioEngine::audioSampleTimer += std::min(next, end) - AudioEngine::audioSampleTimer;
	}
}
} // namespace clock_ticks
