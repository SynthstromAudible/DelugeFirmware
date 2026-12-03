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
#pragma once

#include "synth/matrix_float/descriptors.h"
#include "synth/matrix_float/math.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <string_view>

/// @file
/// @brief The float mod matrix's LFOs: each its own kind by its settings (scope, trigger, sync, shape, start phase),
/// evaluated once a block. Shapes are computed, not tabled; random shapes draw from a hash of the LFO's seed and its
/// cycle, so every architecture computes the same values.
namespace deluge::synth::matrix_float {

/// @brief An LFO's wave.
enum class LfoShape : uint8_t { SINE, TRIANGLE, SQUARE, SAW, SAMPLE_AND_HOLD, RANDOM_WALK, WARBLER };
/// @brief When an LFO restarts.
enum class LfoTrigger : uint8_t {
	FREE, ///< Never: it runs on.
	NOTE, ///< At a part's start (a part LFO), or at each new note (a layer LFO).
};
/// @brief An LFO's rate: its rate param, or a note division at the tempo.
enum class LfoSync : uint8_t { FREE, D1, D2, D4, D8, D16, D32 };
/// @brief A synced division's feel.
enum class LfoFeel : uint8_t { STRAIGHT, TRIPLET, DOTTED };

inline constexpr std::array<std::string_view, 7> kLfoShapeNames{"sine",          "triangle",   "square", "saw",
                                                                "sampleAndHold", "randomWalk", "warbler"};
inline constexpr std::array<std::string_view, 2> kLfoTriggerNames{"free", "note"};
inline constexpr std::array<std::string_view, 7> kLfoSyncNames{"free", "1", "2", "4", "8", "16", "32"};
inline constexpr std::array<std::string_view, 3> kLfoFeelNames{"straight", "triplet", "dotted"};

/// @brief An LFO's kind.
struct LfoSettings {
	ModScope scope = ModScope::LAYER;
	LfoTrigger trigger = LfoTrigger::FREE;
	LfoSync sync = LfoSync::FREE;
	LfoFeel feel = LfoFeel::STRAIGHT;
	LfoShape shape = LfoShape::SINE;
	f32 phase = 0.f; ///< 0 to 1: where a restart begins, and a synced free LFO's offset from the beat.
	bool operator==(const LfoSettings&) const = default;
};

/// @brief The song's clock at a block's first sample, as the host gave it.
struct Clock {
	f32 tempo = 120.f;       ///< Beats per minute.
	double beat = 0.0;       ///< Beats from the song's start.
	bool playing = false;    ///< The song plays.
	bool valid = false;      ///< The host gave a tempo: without one, 120 BPM.
	bool beat_valid = false; ///< The host gave its beat: without it, no lock.
};

/// @brief An LFO's state between blocks.
struct LfoState {
	f32 phase = 0.f;     ///< 0 to 1 within the cycle.
	uint32_t halves = 0; ///< Half cycles completed: the random shapes' draws count them.
	f32 held = 0.f;      ///< Sample-and-hold's and the random walk's value.
	f32 from = 0.f;      ///< The warbler's last target.
	f32 to = 0.f;        ///< The warbler's next target.
	uint32_t seed = 0;
};

/// @brief The matrix's one hash (lowbias32).
[[nodiscard]] constexpr uint32_t hash32(uint32_t x) {
	x ^= x >> 16;
	x *= 0x7feb352dU;
	x ^= x >> 15;
	x *= 0x846ca68bU;
	x ^= x >> 16;
	return x;
}

/// @brief A value in [−1, 1) drawn from @p seed's @p n th draw.
[[nodiscard]] inline f32 draw(uint32_t seed, uint32_t n) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	return (static_cast<f32>(hash32(seed ^ (n * 0x9E3779B9U)) >> 8) * 0x1p-23f) - 1.f;
}

/// @brief The beats one cycle of @p sync with @p feel spans (4 for a whole note).
[[nodiscard]] inline f32 beats_per_cycle(LfoSync sync, LfoFeel feel) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	constexpr std::array<f32, 7> kBeats{0.f, 4.f, 2.f, 1.f, 0.5f, 0.25f, 0.125f};
	const f32 beats = kBeats[static_cast<std::size_t>(sync)];
	switch (feel) {
	case LfoFeel::TRIPLET:
		return beats * (2.f / 3.f);
	case LfoFeel::DOTTED:
		return beats * 1.5f;
	case LfoFeel::STRAIGHT:
		break;
	}
	return beats;
}

/// @brief The LFO's rate in Hz: its rate param, or its division at the clock's tempo (120 BPM with no clock).
[[nodiscard]] inline f32 lfo_hz(const LfoSettings& s, f32 rate_param, const Clock& clock) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	if (s.sync == LfoSync::FREE) {
		return rate_param;
	}
	const f32 tempo = clock.valid ? std::clamp(clock.tempo, 1.f, 999.f) : 120.f;
	return (tempo / 60.f) / beats_per_cycle(s.sync, s.feel);
}

/// @brief Whether the LFO's phase follows the clock's beat: synced, free-running, and the song playing.
[[nodiscard]] inline bool locks_to_beat(const LfoSettings& s, const Clock& clock) {
	return s.sync != LfoSync::FREE && s.trigger == LfoTrigger::FREE && clock.valid && clock.beat_valid && clock.playing;
}

namespace detail {
/// @brief The phase a beat-locked LFO has at the clock's beat, in [0, 1) (a beat before the song's start too).
[[nodiscard]] inline f32 locked_phase(const LfoSettings& s, const Clock& clock) {
	const double cycles =
	    (clock.beat / static_cast<double>(beats_per_cycle(s.sync, s.feel))) + static_cast<double>(s.phase);
	const auto phase = static_cast<f32>(cycles - std::floor(cycles));
	return phase < 1.f ? phase : 0.f;
}
/// @brief @p state on by @p cycles (≥ 0), drawing the random shapes' new values at the half cycles it crosses.
inline void move(const LfoSettings& s, LfoState& state, f32 cycles) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	f32 phase = state.phase + cycles;
	const auto halves_before = static_cast<uint32_t>(state.phase * 2.f);
	const auto halves_after = static_cast<uint32_t>(phase * 2.f);
	// A block crosses at most a few half cycles at any rate the params allow: each draw in turn. Crossing h + 1 half
	// cycles from the phase's 0, an even count is a whole cycle's boundary
	for (uint32_t h = halves_before; h < halves_after; ++h) {
		++state.halves;
		if (s.shape == LfoShape::WARBLER) {
			state.from = state.to;
			state.to = draw(state.seed, state.halves);
		}
		else if (((h + 1U) & 1U) == 0U) { // a whole cycle
			if (s.shape == LfoShape::SAMPLE_AND_HOLD) {
				state.held = draw(state.seed, state.halves);
			}
			else if (s.shape == LfoShape::RANDOM_WALK) {
				state.held = std::clamp(state.held + (0.5f * draw(state.seed, state.halves)), -1.f, 1.f);
			}
		}
	}
	state.phase = phase - static_cast<f32>(static_cast<int32_t>(phase));
}
} // namespace detail

/// @brief Starts @p state for an LFO of @p s with @p seed: at its start phase, or the beat's when it locks. A part LFO
/// that runs free (no note restarts it, no beat to lock to) starts at its phase plus one drawn from @p seed, so a
/// chord's parts do not move together.
inline void lfo_start(const LfoSettings& s, LfoState& state, uint32_t seed, const Clock& clock) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	f32 phase = s.phase;
	if (locks_to_beat(s, clock)) {
		phase = detail::locked_phase(s, clock);
	}
	else if (s.scope == ModScope::PART && s.trigger == LfoTrigger::FREE) {
		phase = phase + ((draw(seed, 0x5CA7U) + 1.f) * 0.5f);
		phase = phase - static_cast<f32>(static_cast<int32_t>(phase));
	}
	state = LfoState{.phase = phase, .seed = seed};
	state.held = s.shape == LfoShape::SAMPLE_AND_HOLD ? draw(seed, 0) : 0.f;
	state.from = draw(seed, 0);
	state.to = draw(seed, 1);
	state.halves = 1;
}

/// @brief The LFO's value at its phase, −1 to 1.
[[nodiscard]] inline f32 lfo_value(const LfoSettings& s, const LfoState& state) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	const f32 p = state.phase;
	switch (s.shape) {
	case LfoShape::SINE:
		return sine(p);
	case LfoShape::TRIANGLE:
		if (p < 0.25f) {
			return 4.f * p;
		}
		return p < 0.75f ? 2.f - (4.f * p) : (4.f * p) - 4.f;
	case LfoShape::SQUARE:
		return p < 0.5f ? 1.f : -1.f;
	case LfoShape::SAW:
		return (2.f * p) - 1.f;
	case LfoShape::SAMPLE_AND_HOLD:
	case LfoShape::RANDOM_WALK:
		return state.held;
	case LfoShape::WARBLER: {
		const f32 twice = 2.f * p;
		const f32 t = twice - static_cast<f32>(static_cast<int32_t>(twice));
		return state.from + ((state.to - state.from) * ((t * t) * (3.f - (2.f * t))));
	}
	}
	return 0.f;
}

/// @brief @p state on by a block of @p samples at @p hz, or to the clock's next beat position when it locks.
inline void lfo_advance(const LfoSettings& s, LfoState& state, f32 hz, uint32_t samples, f32 sample_rate,
                        const Clock& next) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	if (locks_to_beat(s, next)) {
		const f32 target = detail::locked_phase(s, next);
		const f32 ahead = target >= state.phase ? target - state.phase : (target + 1.f) - state.phase;
		detail::move(s, state, ahead);
		state.phase = target;
		return;
	}
	detail::move(s, state, (hz * static_cast<f32>(samples)) / sample_rate);
}

} // namespace deluge::synth::matrix_float
