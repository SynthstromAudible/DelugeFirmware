#pragma once

/// @file
/// @brief The transport's ticks driven as the audio routine drives them, for specs that play a song on the host.

#include "playback/playback_handler.h"
#include "processing/engines/audio_engine.h"

#include <cstdint>

namespace deluge::ui::test {

/// @brief The transport's ticks due by @p now actioned in time order, each at its own time, as the audio routine
///        actions them while it renders: a swung tick scheduled before the next timer tick goes first, and is
///        rescheduled after. A timer tick actioned with swung ticks still pending behind it would step them itself,
///        and a step whose next event is 0 ticks away (a MIDI lane interpolating by ticks) would never move on.
inline void run_transport_ticks_until(uint32_t now) {
	for (int32_t n = 0; n < 100'000 && playbackHandler.isEitherClockActive() && !playbackHandler.ticksHeld(); ++n) {
		uint32_t next = now + 1;
		bool swung = false;
		if (playbackHandler.isInternalClockActive()) {
			next = static_cast<uint32_t>(playbackHandler.timeNextTimerTickBig >> 32);
		}
		if (playbackHandler.swungTickScheduled
		    && static_cast<int32_t>(playbackHandler.scheduledSwungTickTime - next) < 0) {
			next = playbackHandler.scheduledSwungTickTime;
			swung = true;
		}
		if (static_cast<int32_t>(next - now) > 0) {
			break;
		}
		AudioEngine::audioSampleTimer = next;
		if (swung) {
			playbackHandler.actionSwungTick();
			playbackHandler.scheduleSwungTick();
		}
		else {
			playbackHandler.actionTimerTick();
		}
	}
	AudioEngine::audioSampleTimer = now;
}

} // namespace deluge::ui::test
