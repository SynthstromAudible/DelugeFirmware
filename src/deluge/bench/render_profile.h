#pragma once

/// @file
/// @brief The stream bench's render splits: PMU cycles in each voice render, in each Sound's patching and in each voice
/// note-on, summed per stream-bench phase. Compiled to nothing outside a device stream-bench image.

#include <cstdint>

namespace deluge::bench::render_profile {

/// Cycle sums for one phase.
struct Totals {
	uint64_t voice_render;
	uint64_t sound_patch;
	uint64_t voice_note_on;
	uint32_t voice_blocks;
	uint32_t sound_blocks;
	uint32_t note_ons;
	uint32_t culled_voices;           ///< Voices the CPU cull released, terminated or killed.
	int32_t direness_max;             ///< The highest CPU direness the render reached.
	uint64_t voice_render_by_kind[4]; ///< voice_render's cycles, split by VoiceKind.
	uint64_t voice_frames_by_kind[4]; ///< Voice-frames rendered (voices × window frames), split by VoiceKind.
	uint32_t stolen_voices;           ///< Voices a note-on over budget stole.
	uint64_t players;                 ///< Cycles in the players' block work (players::playBlock).
};

extern Totals g_totals;

#if defined(DELUGE_STREAM_BENCH) && defined(__arm__)
[[nodiscard]] [[gnu::always_inline]] inline uint32_t cycles() {
	uint32_t v;
	asm volatile("mrc p15, 0, %0, c9, c13, 0" : "=r"(v));
	return v;
}
/// PMCR.E on, PMCR.D off (count every cycle), the cycle counter enabled.
inline void enable() {
	uint32_t pmcr;
	asm volatile("mrc p15, 0, %0, c9, c12, 0" : "=r"(pmcr));
	pmcr = (pmcr | 1U) & ~(1U << 3);
	asm volatile("mcr p15, 0, %0, c9, c12, 0" ::"r"(pmcr));
	asm volatile("mcr p15, 0, %0, c9, c12, 1" ::"r"(1U << 31));
}
#else
[[nodiscard]] inline uint32_t cycles() {
	return 0;
}
inline void enable() {
}
#endif

/// @brief Calls @p note_on, a voice note-on returning whether it started, and adds its cycles to the note-on split.
template <typename NoteOn>
[[nodiscard]] inline bool timed_note_on(NoteOn&& note_on) {
#if defined(DELUGE_STREAM_BENCH)
	const uint32_t t0 = cycles();
	const bool started = note_on();
	g_totals.voice_note_on += cycles() - t0;
	++g_totals.note_ons;
	return started;
#else
	return note_on();
#endif
}

} // namespace deluge::bench::render_profile
