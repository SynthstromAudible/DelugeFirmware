#pragma once

/// @file
/// @brief The render's stats on the `audio` channel: cycles in each voice render by kind and the frames it rendered, in
///        each Sound's patching, in each voice note-on and in the players' block work, and the voices the CPU cull
///        and the voice budget took. Compiled in at a trace floor, reported by the heartbeat while `audio` is at trace,
///        and taken per phase by the stream bench. Below the floor each add, and the cycle reads that feed it, is
///        nothing.

#include "deluge_base_events.h"
#include "libdeluge/clock.h"
#include "libdeluge/trace.h"

import std.compat;
import deluge.base.profile;

namespace deluge::render_stats {

/// @brief Whether the stats are compiled in: the cycle reads that feed them are, too.
inline constexpr bool kCompiled = profile::kCompiled;

/// @brief The cycle counter, or 0 below the floor (so nothing reads it).
[[nodiscard]] [[gnu::always_inline]] inline uint32_t cycles() {
	if constexpr (kCompiled) {
		return deluge_cycle_count();
	}
	else {
		return 0;
	}
}

/// @brief One voice's render of @p elapsed cycles for a Sound of voice kind @p kind (0 oscillator, 1 sample, 2 FM,
///        3 ring mod), which rendered @p frames frames.
inline void voice_render(std::size_t kind, uint32_t elapsed, uint32_t frames) {
	switch (kind) {
	case 0:
		profile::add<"audio", "voice render osc">(elapsed);
		profile::add<"audio", "voice frames osc">(frames);
		break;
	case 1:
		profile::add<"audio", "voice render sample">(elapsed);
		profile::add<"audio", "voice frames sample">(frames);
		break;
	case 2:
		profile::add<"audio", "voice render fm">(elapsed);
		profile::add<"audio", "voice frames fm">(frames);
		break;
	default:
		profile::add<"audio", "voice render ringmod">(elapsed);
		profile::add<"audio", "voice frames ringmod">(frames);
		break;
	}
}

/// @brief One Sound's patching, of @p elapsed cycles.
inline void sound_patch(uint32_t elapsed) {
	profile::add<"audio", "sound patch">(elapsed);
}

/// @brief One voice note-on that ran, of @p elapsed cycles.
inline void note_on(uint32_t elapsed) {
	profile::add<"audio", "note on">(elapsed);
}

/// @brief The players' block work, of @p elapsed cycles.
inline void players(uint32_t elapsed) {
	profile::add<"audio", "players">(elapsed);
}

/// @brief @p voices voices the CPU cull released, terminated or killed in one pass.
inline void culled(uint32_t voices) {
	profile::add<"audio", "culled voices">(voices);
}

/// @brief One voice a note-on over the voice budget stole.
inline void stolen() {
	profile::add<"audio", "stolen voices">(1);
}

/// @brief The CPU direness, @p direness, as it rose: the stat's max is the highest it reached.
inline void direness(int32_t direness) {
	profile::add<"audio", "direness">(static_cast<uint32_t>(direness));
}

/// @brief Every render stat, taken at once (each reset as it is taken).
struct Taken {
	std::array<DelugeStat, 4> voice_render; ///< By kind, as voice_render() numbers them.
	std::array<DelugeStat, 4> voice_frames; ///< By kind.
	DelugeStat sound_patch;
	DelugeStat note_on;
	DelugeStat players;
	DelugeStat culled;
	DelugeStat stolen;
	DelugeStat direness;
};

/// @brief Takes every render stat into the result and resets it: the stream bench's measure of one phase.
inline Taken take() {
	Taken t{};
	if constexpr (kCompiled) {
		const auto from = [](DelugeStat& stat, DelugeStat& into) { deluge_stat_take(&stat, &into); };
		from(profile::stat<"audio", "voice render osc">(), t.voice_render[0]);
		from(profile::stat<"audio", "voice render sample">(), t.voice_render[1]);
		from(profile::stat<"audio", "voice render fm">(), t.voice_render[2]);
		from(profile::stat<"audio", "voice render ringmod">(), t.voice_render[3]);
		from(profile::stat<"audio", "voice frames osc">(), t.voice_frames[0]);
		from(profile::stat<"audio", "voice frames sample">(), t.voice_frames[1]);
		from(profile::stat<"audio", "voice frames fm">(), t.voice_frames[2]);
		from(profile::stat<"audio", "voice frames ringmod">(), t.voice_frames[3]);
		from(profile::stat<"audio", "sound patch">(), t.sound_patch);
		from(profile::stat<"audio", "note on">(), t.note_on);
		from(profile::stat<"audio", "players">(), t.players);
		from(profile::stat<"audio", "culled voices">(), t.culled);
		from(profile::stat<"audio", "stolen voices">(), t.stolen);
		from(profile::stat<"audio", "direness">(), t.direness);
	}
	return t;
}

} // namespace deluge::render_stats
