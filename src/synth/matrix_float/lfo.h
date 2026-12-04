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

#include "dsp/core/pack.h"
#include "dsp/core/pack_f32.h"
#include "dsp/float/osc/u32_pack.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <string_view>
#include <tuple>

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

namespace lanes {
/// How many lanes a V has: 1 for f32, N for a Pack<f32, N>.
template <class V>
inline constexpr std::size_t kCount = 1;
template <std::size_t N>
inline constexpr std::size_t kCount<dsp::Pack<f32, N>> = N;
/// Lane @p l of @p v.
[[nodiscard]] inline f32 get(f32 v, std::size_t /*l*/) {
	return v;
}
template <std::size_t N>
[[nodiscard]] inline f32 get(const dsp::Pack<f32, N>& v, std::size_t l) {
	return v.get(l);
}
[[nodiscard]] inline uint32_t get(uint32_t v, std::size_t /*l*/) {
	return v;
}
template <std::size_t N>
[[nodiscard]] inline uint32_t get(const dsp::fp::U32Pack<N>& v, std::size_t l) {
	return v.get(l);
}
inline void set(uint32_t& v, std::size_t /*l*/, uint32_t x) {
	v = x;
}
template <std::size_t N>
inline void set(dsp::fp::U32Pack<N>& v, std::size_t l, uint32_t x) {
	v.set(l, x);
}
/// Lane @p l of @p v set to @p x.
inline void set(f32& v, std::size_t /*l*/, f32 x) {
	v = x;
}
template <std::size_t N>
inline void set(dsp::Pack<f32, N>& v, std::size_t l, f32 x) {
	v.set(l, x);
}
} // namespace lanes

/// @brief LFOs' states between blocks, one per lane of @p V (f32, or a Pack of a part's or a layer's four): their
/// shapes are computed for every lane at once; each starts and moves on by itself.
template <class V>
struct LfoBank {
	static constexpr std::size_t kLanes = lanes::kCount<V>; ///< LFOs in the bank.
	V phase{};                                              ///< 0 to 1 within the cycle.
	V held{};                                               ///< Sample-and-hold's and the random walk's value.
	V from{};                                               ///< The warbler's last target.
	V to{};                                                 ///< The warbler's next target.
	dsp::fp::U32Of<V> halves{uint32_t{0}}; ///< Half cycles completed: the random shapes' draws count them.
	dsp::fp::U32Of<V> seed{uint32_t{0}};
	// NOLINTNEXTLINE(readability-identifier-naming): `fields` is the name set_lane requires.
	static constexpr auto fields = std::make_tuple(&LfoBank::phase, &LfoBank::held, &LfoBank::from, &LfoBank::to,
	                                               &LfoBank::halves, &LfoBank::seed);
};
/// @brief One LFO's state.
using LfoState = LfoBank<f32>;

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
/// @brief Lane @p l of @p b on by @p cycles (≥ 0), drawing the random shapes' new values at the half cycles it
/// crosses.
template <class V>
void move(const LfoSettings& s, LfoBank<V>& b, std::size_t l, f32 cycles) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	const f32 was = lanes::get(b.phase, l);
	const f32 phase = was + cycles;
	const auto halves_before = static_cast<uint32_t>(was * 2.f);
	const auto halves_after = static_cast<uint32_t>(phase * 2.f);
	// A block crosses at most a few half cycles at any rate the params allow: each draw in turn. Crossing h + 1 half
	// cycles from the phase's 0, an even count is a whole cycle's boundary
	for (uint32_t h = halves_before; h < halves_after; ++h) {
		const uint32_t n = lanes::get(b.halves, l) + 1U;
		lanes::set(b.halves, l, n);
		if (s.shape == LfoShape::WARBLER) {
			lanes::set(b.from, l, lanes::get(b.to, l));
			lanes::set(b.to, l, draw(lanes::get(b.seed, l), n));
		}
		else if (((h + 1U) & 1U) == 0U) { // a whole cycle
			if (s.shape == LfoShape::SAMPLE_AND_HOLD) {
				lanes::set(b.held, l, draw(lanes::get(b.seed, l), n));
			}
			else if (s.shape == LfoShape::RANDOM_WALK) {
				lanes::set(b.held, l,
				           std::clamp(lanes::get(b.held, l) + (0.5f * draw(lanes::get(b.seed, l), n)), -1.f, 1.f));
			}
		}
	}
	lanes::set(b.phase, l, phase - static_cast<f32>(static_cast<int32_t>(phase)));
}

/// The shapes every lane's phase gives: each lane takes its own.
template <class V>
struct Shapes {
	V sine, triangle, square, saw, warble;
};
template <class V>
[[nodiscard]] Shapes<V> shapes(const LfoBank<V>& b) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	using dsp::select;
	using dsp::trunc_nonnegative;
	const V p = b.phase;
	const V four = V{4.f} * p;
	const V twice = V{2.f} * p;
	const V t = twice - trunc_nonnegative(twice);
	return {
	    .sine = sine(p),
	    .triangle = select(p < V{0.25f}, four, select(p < V{0.75f}, V{2.f} - four, four - V{4.f})),
	    .square = select(p < V{0.5f}, V{1.f}, V{-1.f}),
	    .saw = twice - V{1.f},
	    .warble = b.from + ((b.to - b.from) * ((t * t) * (V{3.f} - (V{2.f} * t)))),
	};
}
/// Lane @p l 's value for its shape @p shape.
template <class V>
[[nodiscard]] f32 pick(LfoShape shape, const Shapes<V>& all, const LfoBank<V>& b, std::size_t l) {
	switch (shape) {
	case LfoShape::SINE:
		return lanes::get(all.sine, l);
	case LfoShape::TRIANGLE:
		return lanes::get(all.triangle, l);
	case LfoShape::SQUARE:
		return lanes::get(all.square, l);
	case LfoShape::SAW:
		return lanes::get(all.saw, l);
	case LfoShape::SAMPLE_AND_HOLD:
	case LfoShape::RANDOM_WALK:
		return lanes::get(b.held, l);
	case LfoShape::WARBLER:
		return lanes::get(all.warble, l);
	}
	return 0.f;
}
} // namespace detail

/// @brief Starts lane @p l of @p b for an LFO of @p s with @p seed: at its start phase, or the beat's when it locks.
/// A part LFO that runs free (no note restarts it, no beat to lock to) starts at its phase plus one drawn from @p seed,
/// so a chord's parts do not move together.
template <class V>
void lfo_start(const LfoSettings& s, LfoBank<V>& b, uint32_t seed, const Clock& clock, std::size_t l = 0) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	f32 phase = s.phase;
	if (locks_to_beat(s, clock)) {
		phase = detail::locked_phase(s, clock);
	}
	else if (s.scope == ModScope::PART && s.trigger == LfoTrigger::FREE) {
		phase = phase + ((draw(seed, 0x5CA7U) + 1.f) * 0.5f);
		phase = phase - static_cast<f32>(static_cast<int32_t>(phase));
	}
	lanes::set(b.phase, l, phase);
	lanes::set(b.held, l, s.shape == LfoShape::SAMPLE_AND_HOLD ? draw(seed, 0) : 0.f);
	lanes::set(b.from, l, draw(seed, 0));
	lanes::set(b.to, l, draw(seed, 1));
	lanes::set(b.seed, l, seed);
	lanes::set(b.halves, l, 1U);
}

/// @brief The LFO's value at its phase, −1 to 1.
[[nodiscard]] inline f32 lfo_value(const LfoSettings& s, const LfoState& state) {
	return detail::pick(s.shape, detail::shapes(state), state, 0);
}

/// @brief One LFO of @p s over lanes (each a part's), −1 to 1: its shape alone, for every lane at once.
template <class V>
[[nodiscard]] V lfo_values(const LfoSettings& s, const LfoBank<V>& b) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	using dsp::select;
	const V p = b.phase;
	switch (s.shape) {
	case LfoShape::SINE:
		return sine(p);
	case LfoShape::TRIANGLE: {
		const V four = V{4.f} * p;
		return select(p < V{0.25f}, four, select(p < V{0.75f}, V{2.f} - four, four - V{4.f}));
	}
	case LfoShape::SQUARE:
		return select(p < V{0.5f}, V{1.f}, V{-1.f});
	case LfoShape::SAW:
		return (V{2.f} * p) - V{1.f};
	case LfoShape::SAMPLE_AND_HOLD:
	case LfoShape::RANDOM_WALK:
		return b.held;
	case LfoShape::WARBLER:
		break;
	}
	return detail::shapes(b).warble;
}

/// @brief Each lane's value, −1 to 1, lane k's LFO of @p s[k]: the shapes computed for every lane at once.
template <std::size_t N>
[[nodiscard]] std::array<f32, N> lfo_values(const std::array<LfoSettings, N>& s, const LfoBank<dsp::Pack<f32, N>>& b) {
	const detail::Shapes<dsp::Pack<f32, N>> all = detail::shapes(b);
	std::array<f32, N> out{};
	for (std::size_t k = 0; k < N; ++k) {
		out[k] = detail::pick(s[k].shape, all, b, k);
	}
	return out;
}

/// @brief Lane @p l of @p b on by a block of @p samples at @p hz, or to the clock's next beat position when it locks.
template <class V>
void lfo_advance(const LfoSettings& s, LfoBank<V>& b, f32 hz, uint32_t samples, f32 sample_rate, const Clock& next,
                 std::size_t l = 0) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	if (locks_to_beat(s, next)) {
		const f32 target = detail::locked_phase(s, next);
		const f32 was = lanes::get(b.phase, l);
		const f32 ahead = target >= was ? target - was : (target + 1.f) - was;
		detail::move(s, b, l, ahead);
		lanes::set(b.phase, l, target);
		return;
	}
	detail::move(s, b, l, (hz * static_cast<f32>(samples)) / sample_rate);
}

} // namespace deluge::synth::matrix_float
