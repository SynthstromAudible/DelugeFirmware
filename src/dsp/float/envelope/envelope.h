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

#include "dsp/core/kernel.h"
#include "dsp/core/pack.h"
#include "dsp/core/pack_f32.h"
#include "dsp/core/poly_kernel.h"
#include "dsp/core/sample.h"
#include "dsp/core/sample_lanes.h"
#include "dsp/float/envelope/curve.h"
#include "dsp/float/envelope/stages.h"
#include "dsp/float/osc/u32_pack.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cassert>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <numbers>
#include <tuple>

/// @file
/// @brief fp::Envelope: an envelope of timed segments along main's curves, written once over its value type so
/// Poly runs a copy per lane, each lane in its own stage.
namespace deluge::dsp::fp {

/// @brief The most segments a program holds.
inline constexpr std::size_t kMaxSegments = 8;
/// @brief A segment's `next` (and a program's `release`) when there is none: the envelope rests at 0 (or ignores a
/// gate-off).
inline constexpr f32 kOff = -1.f;
/// @brief The length of a segment that never ends by itself: it stays at its target.
inline constexpr f32 kForever = std::numeric_limits<f32>::infinity();

/// @brief One stage of a program, over V; the flags and the index are 0/1 or whole numbers held in V.
template <class V>
struct Segment {
	V target{};    ///< The level the segment ends at.
	V length{1.f}; ///< Its length, in samples; kForever to stay at `target`.
	V curve{}; ///< Its curve, in octaves (to 24 either way): positive is steep at the start, negative at the end, 0 is
	           ///< a line.
	V next{kOff}; ///< The segment entered at its end, or kOff.
	V fall{};     ///< A `follow` segment's length while it falls.
	V follow{};   ///< 1 to slew to `target`, wherever it moves, until a gate event: over `length` while it rises and
	              ///< `fall` while it falls, main's AR; a `curve` of 0 or less in a line.
	V resume{};   ///< 1 to enter it where its curve from 0 reaches the level there is, so a retrigger is shorter.
	// NOLINTNEXTLINE(readability-identifier-naming): `fields` is the name poly_kernel requires.
	static constexpr auto fields = std::tuple{&Segment::target, &Segment::length, &Segment::curve, &Segment::next,
	                                          &Segment::fall,   &Segment::follow, &Segment::resume};
};

/// @brief A program: its segments (the first is entered by a gate-on), the segment a gate-off enters, and the level a
/// gate-on restarts from.
struct Program {
	std::array<Segment<f32>, kMaxSegments> segments{}; ///< The stages.
	f32 release = kOff;                                ///< The segment a gate-off enters, or kOff to ignore it.
	/// The level a gate-on enters segment 0 from (a sweep that restarts at 1), or kOff (any negative) to start from the
	/// level there is, so a retrigger never jumps.
	f32 restart = kOff;
};

/// @brief Each stage's curve, in octaves; main's classic shape.
struct Curves {
	f32 attack = 4.f;
	f32 decay = 8.f;
	f32 release = 8.f;
};

namespace detail {
/// An attack to 1 in @p length samples, entering @p next.
[[nodiscard]] inline Segment<f32> attack_segment(f32 length, f32 curve, f32 next) {
	return {
	    .target = 1.f, .length = length, .curve = curve, .next = next, .fall = length, .follow = 0.f, .resume = 1.f};
}
/// A stage to @p target in @p length samples, entering @p next.
[[nodiscard]] inline Segment<f32> segment(f32 target, f32 length, f32 curve, f32 next) {
	return {
	    .target = target, .length = length, .curve = curve, .next = next, .fall = length, .follow = 0.f, .resume = 0.f};
}
/// A stage that stays at @p level until a gate event.
[[nodiscard]] inline Segment<f32> hold_segment(f32 level) {
	return {.target = level,
	        .length = kForever,
	        .curve = 0.f,
	        .next = kOff,
	        .fall = kForever,
	        .follow = 0.f,
	        .resume = 0.f};
}
} // namespace detail

/// @brief Attack, decay, sustain, release. Lengths in samples, as for every program; under a sample counts as one.
[[nodiscard]] inline Program adsr(f32 attack, f32 decay, f32 sustain, f32 release, const Curves& curves) {
	Program p;
	p.segments[0] = detail::attack_segment(attack, curves.attack, 1.f);
	p.segments[1] = detail::segment(sustain, decay, curves.decay, 2.f);
	p.segments[2] = detail::hold_segment(sustain);
	p.segments[3] = detail::segment(0.f, release, curves.release, kOff);
	p.release = 3.f;
	return p;
}
/// @brief Attack then decay to 0, ignoring gate-off.
[[nodiscard]] inline Program ad(f32 attack, f32 decay, const Curves& curves) {
	Program p;
	p.segments[0] = detail::attack_segment(attack, curves.attack, 1.f);
	p.segments[1] = detail::segment(0.f, decay, curves.decay, kOff);
	return p;
}
/// @brief Attack, a hold at 1 for @p hold samples, then decay to 0, ignoring gate-off.
[[nodiscard]] inline Program ahd(f32 attack, f32 hold, f32 decay, const Curves& curves) {
	Program p;
	p.segments[0] = detail::attack_segment(attack, curves.attack, 1.f);
	p.segments[1] = detail::segment(1.f, hold, 0.f, 2.f);
	p.segments[2] = detail::segment(0.f, decay, curves.decay, kOff);
	return p;
}
/// @brief Attack, a hold at 1 while the gate is, release.
[[nodiscard]] inline Program asr(f32 attack, f32 release, const Curves& curves) {
	Program p;
	p.segments[0] = detail::attack_segment(attack, curves.attack, 1.f);
	p.segments[1] = detail::hold_segment(1.f);
	p.segments[2] = detail::segment(0.f, release, curves.release, kOff);
	p.release = 2.f;
	return p;
}
/// @brief While the gate is, a slew to @p level along the decay's curve, over @p attack rising and @p release falling;
/// then release. MPE is this with a level its owner moves.
[[nodiscard]] inline Program ar(f32 attack, f32 release, f32 level, const Curves& curves) {
	Program p;
	p.segments[0] = {.target = level,
	                 .length = attack,
	                 .curve = curves.decay,
	                 .next = kOff,
	                 .fall = release,
	                 .follow = 1.f,
	                 .resume = 0.f};
	p.segments[1] = detail::segment(0.f, release, curves.release, kOff);
	p.release = 1.f;
	return p;
}
/// @brief A DX7-shaped program: straight to @p levels[0], to @p levels[1], to @p levels[2] where it holds; a gate-off
/// goes to @p levels[3], where it stays. @p times are the stages' lengths.
[[nodiscard]] inline Program four_segment(std::array<f32, 4> levels, std::array<f32, 4> times) {
	Program p;
	p.segments[0] = detail::segment(levels[0], times[0], 0.f, 1.f);
	p.segments[1] = detail::segment(levels[1], times[1], 0.f, 2.f);
	p.segments[2] = detail::segment(levels[2], times[2], 0.f, 3.f);
	p.segments[3] = detail::hold_segment(levels[2]);
	p.segments[4] = detail::segment(levels[3], times[3], 0.f, 5.f);
	p.segments[5] = detail::hold_segment(levels[3]);
	p.release = 4.f;
	return p;
}
/// @brief Straight to @p high and to @p low in @p time samples each, forever.
[[nodiscard]] inline Program looping(f32 low, f32 high, f32 time) {
	Program p;
	p.segments[0] = detail::segment(high, time, 0.f, 1.f);
	p.segments[1] = detail::segment(low, time, 0.f, 0.f);
	return p;
}

namespace detail {
/// @brief How many lanes a V has.
template <class V>
inline constexpr std::size_t kLanes = sizeof(V) / sizeof(f32);

/// @brief The bits of lane @p l of @p v.
[[nodiscard, gnu::always_inline]] inline uint32_t lane_bits(const f32& v, std::size_t /*l*/) {
	return std::bit_cast<uint32_t>(v);
}
template <std::size_t N>
[[nodiscard, gnu::always_inline]] inline uint32_t lane_bits(const Pack<f32, N>& v, std::size_t l) {
	return bits(v).get(l);
}

/// @brief The least lane of @p v.
[[nodiscard, gnu::always_inline]] inline f32 least(f32 v) {
	return v;
}
template <std::size_t N>
[[nodiscard, gnu::always_inline]] inline f32 least(Pack<f32, N> v) {
	if constexpr (N == 4) {
		return least(min(low(v), high(v)));
	}
	else {
		return min(v, swapped(v)).get(0);
	}
}
} // namespace detail

/// @brief An envelope of timed segments: each runs from the level there is to its target along main's curve.
/// @details The step is the run's map alone: `b += c; v = b + v·a`. `prepare_run` anchors each lane's level on its
/// curve at the run's start, exactly, and sets the map for the run: affine, the curve's own asymptote (a curve at a
/// constant rate is one), or quadratic where the run covers so little of the curve that the affine's slope would round.
/// A stage's end is a run's end, where the lane enters its next stage, the fraction of a sample past the end carried.
///
/// **Settings** reach a running stage once a block, in `prepare`: its phase is kept, and a level that is then off its
/// curve goes in a straight line to where the curve is 32 samples on.
struct Envelope {
	/// `at` where there is no segment whose settings to follow.
	static constexpr uint32_t kNowhere = 0xFFFFFFFFU;

	using value_type = f32; ///< The level, 0 to 1 for the shipped programs.
	using step_type = f32;  ///< One step per sample.

	/// @brief What the owner sets. A running stage is followed by its segment's number: a program of another shape set
	/// under a sounding note goes on in that segment, whatever it is.
	struct Settings {
		Program program{}; ///< The stages.
	};

	/// @brief The program, over V; no length under a sample.
	template <class V>
	struct CoefficientsT {
		std::array<Segment<V>, kMaxSegments> segments{}; ///< The stages.
		V release{kOff};                                 ///< The segment a gate-off enters, or kOff.
		V restart{kOff};                                 ///< The level a gate-on enters from, or kOff.
		// NOLINTNEXTLINE(readability-identifier-naming): `fields` is the name poly_kernel requires.
		static constexpr auto fields =
		    std::tuple{&CoefficientsT::segments, &CoefficientsT::release, &CoefficientsT::restart};
	};
	using Coefficients = CoefficientsT<f32>;

	/// @brief The level, the run's map and the stage, over V. StateT{} rests at 0.
	template <class V>
	struct StateT {
		V v{};    ///< The level.
		V a{1.f}; ///< The map's slope.
		V b{};    ///< The map's offset.
		V c{};    ///< What the offset gains a sample.

		V hi{};             ///< The phase at the last sample, 0 to 1 over the stage; under 0 by less than a sample's
		                    ///< when the stage starts between samples.
		V lo{};             ///< What `hi` rounds off.
		V from{};           ///< The level the stage started at.
		V target{};         ///< The stage's target.
		V length{kForever}; ///< Its length in samples.
		V inverse{};        ///< 1 / length; 0 for kForever.
		V curve{};          ///< Its curve.
		V scale{};          ///< 1 / (2^curve - 1); 0 for a line.
		V decrement{};      ///< curve·ln 2 / length.
		V rate{};           ///< 1 - 2^(-curve / length).
		V most{kForever};   ///< The most samples a run of it takes.
		V gap_left{};       ///< The samples until the level is on its curve again, after a change of settings.
		V slew{};           ///< A slew's length, rising or falling as it is; 0 in no slew.
		V slew_inverse{};   ///< 1 / slew.
		V under{};          ///< What a slew's level, kept in `from`, rounds off.
		V fades{};          ///< 1 in a fade.
		V index{kOff};      ///< The stage's segment, kFading, or kOff at rest (where a gap may still be closing).
		V at{std::bit_cast<f32>(kNowhere)}; ///< The bits of that segment's number, or kNowhere at rest or in a fade.
		V gate{kIdle};                      ///< The samples to a pending gate-on (@ref gate_on_at), or kIdle.
		V release_gate{kIdle};              ///< The samples to a pending gate-off (@ref gate_off_at), or kIdle.
		V fade_gate{kIdle};                 ///< The samples to a pending fade (@ref fade_at), or kIdle.
		V fade_length{};                    ///< That fade's length in samples.
		// NOLINTNEXTLINE(readability-identifier-naming): `step_fields` is the name poly_kernel reads.
		static constexpr auto step_fields = std::tuple{&StateT::v, &StateT::a, &StateT::b, &StateT::c};
		// NOLINTNEXTLINE(readability-identifier-naming): `fields` is the name poly_kernel requires.
		static constexpr auto fields = std::tuple{&StateT::v,         &StateT::a,          &StateT::b,
		                                          &StateT::c,         &StateT::hi,         &StateT::lo,
		                                          &StateT::from,      &StateT::target,     &StateT::length,
		                                          &StateT::inverse,   &StateT::curve,      &StateT::scale,
		                                          &StateT::decrement, &StateT::rate,       &StateT::most,
		                                          &StateT::gap_left,  &StateT::slew,       &StateT::slew_inverse,
		                                          &StateT::under,     &StateT::fades,      &StateT::index,
		                                          &StateT::at,        &StateT::gate,       &StateT::release_gate,
		                                          &StateT::fade_gate, &StateT::fade_length};
	};
	using State = StateT<f32>;

	/// @brief The program of @p settings, made safe to run whatever its numbers: every length at least a sample, every
	/// curve within kMostOctaves, every index a segment's or kOff.
	[[nodiscard]] static Coefficients coefficients(const Settings& settings) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		Coefficients c;
		c.segments = settings.program.segments;
		for (Segment<f32>& g : c.segments) {
			g.length = at_least_a_sample(g.length);
			g.fall = at_least_a_sample(g.fall);
			if (g.follow > 0.5f) { // a slew's length is finite
				g.length = std::min(g.length, kLongest);
				g.fall = std::min(g.fall, kLongest);
			}
			g.curve = a_curve(g.curve);
			g.next = an_index(g.next);
		}
		c.release = an_index(settings.program.release);
		c.restart = settings.program.restart >= 0.f ? settings.program.restart : kOff;
		return c;
	}

	/// @brief Starts segment 0: from the program's restart level, or (kOff) from the level there is, so a retrigger
	/// never jumps.
	static void gate_on(const Coefficients& c, State& s) {
		s.v = stages::start_level(c.restart, s.v);
		start(c, s, 0, s.v);
	}
	/// @brief Enters the release segment from the level there is. A program without one ignores it, as does an envelope
	/// at rest, in a fade, or already in its release.
	static void gate_off(const Coefficients& c, State& s) { release(c, s, 0, s.v); }

	/// @brief A gate-on @p offset samples into the next block (later ones carry over, up to 2^24): as @ref gate_on,
	/// between samples @p offset - 1 and @p offset. Of this and a pending one, the earlier is kept, so it fires once.
	/// @details A pending gate ends a run, so it costs the step nothing: the stage it enters starts where a run does.
	static void gate_on_at(const Coefficients& /*c*/, State& s, uint32_t offset) { arm(s.gate, offset); }
	/// @brief A gate-off @p offset samples into the next block: as @ref gate_off, where @ref gate_on_at fires (its own
	/// countdown). A gate-on and a gate-off due together fire on, then off: a note of no length enters its release.
	static void gate_off_at(const Coefficients& /*c*/, State& s, uint32_t offset) { arm(s.release_gate, offset); }

	/// @brief Fades to 0 along a raised cosine in @p length samples, from any stage; a fade already running keeps the
	/// shorter of what is left of it and @p length, and an envelope at rest ignores it.
	static void fade(State& s, f32 length) { enter_fade(s, 0, s.v, length); }
	/// @brief A fade @p offset samples into the next block: as @ref fade, where @ref gate_on_at fires (its own
	/// countdown). Of this and a pending one, the earlier is kept, with its length. Gates due together fire on, off,
	/// then the fade.
	static void fade_at(State& s, f32 length, uint32_t offset) {
		const f32 before = s.fade_gate;
		arm(s.fade_gate, offset);
		if (s.fade_gate != before) {
			s.fade_length = length;
		}
	}

	/// @brief Takes up each lane's running stage's settings where they changed, then fires the gates due before the
	/// block's first sample.
	template <class V>
	[[gnu::noinline]] static EmptyBlock prepare(const CoefficientsT<V>& c, StateT<V>& s, std::size_t /*n*/) {
		follow_settings(c, s);
		for (std::size_t l = 0; l < detail::kLanes<V>; ++l) {
			if (lane_of(s.gate, l) == 0.f || lane_of(s.release_gate, l) == 0.f || lane_of(s.fade_gate, l) == 0.f)
			    [[unlikely]] {
				fire_due(c, s, l, lane_of(s.v, l));
			}
		}
		return {};
	}

	/// @brief The samples to the first lane's stage end, or to where its map must be set again, at most @p n.
	template <class V>
	[[nodiscard]] [[gnu::always_inline]] static std::size_t run_length(const CoefficientsT<V>& /*c*/,
	                                                                   const StateT<V>& s, std::size_t n) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		const V left = ((V{1.f} - s.hi) - s.lo) * s.length;
		const V most = min(s.most, select(s.gap_left > V{0.f}, s.gap_left, V{kForever}));
		// A pending gate is a run's end; one is never due at a run's start, where it has fired
		const V gates = min(min(select(s.gate > V{0.f}, s.gate, V{kForever}),
		                        select(s.release_gate > V{0.f}, s.release_gate, V{kForever})),
		                    select(s.fade_gate > V{0.f}, s.fade_gate, V{kForever}));
		const f32 samples = detail::least(min(left, min(most, gates)));
		return samples < static_cast<f32>(n) ? static_cast<std::size_t>(samples) : n;
	}

	/// @brief Sets each lane's map for a run of @p m samples, and moves its stage past it.
	template <class V>
	[[gnu::noinline]] static void prepare_run(const CoefficientsT<V>& c, StateT<V>& s, std::size_t m) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		const V samples{static_cast<f32>(m)};
		const V rest = (V{1.f} - s.hi) - s.lo;
		const V exponential = exp2m1(s.curve * rest);
		const auto curved = abs(s.scale) > V{0.f};
		const V span = s.from - s.target;
		const V level = s.target + (span * select(curved, exponential * s.scale, rest));
		// Where the run covers little of the curve: its slope and curvature there
		const V slope = select(curved, ((span * s.scale) * (exponential + V{1.f})) * s.decrement, span * s.inverse);
		const V curvature = slope * s.decrement;
		const auto gentle = (abs(s.decrement) * samples) < V{kGentle};
		s.a = select(gentle, V{1.f}, V{1.f} - s.rate);
		s.b = select(gentle, V{0.f} - (slope + (curvature * V{0.5f})), (s.target - (span * s.scale)) * s.rate);
		s.c = select(gentle, curvature, V{0.f});
		if (any(max(s.gap_left, max(s.slew, s.fades)) > V{0.f})) [[unlikely]] {
			const V before = s.v;
			s.v = level;
			off_curve(s, samples, rest, before);
		}
		else {
			s.v = level;
		}
		// The phase at the run's end, the rounding kept
		const V moved = (samples * s.inverse) + s.lo;
		const V hi = s.hi + moved;
		s.lo = moved - (hi - s.hi);
		s.hi = hi;
		const V left = ((V{1.f} - s.hi) - s.lo) * s.length;
		const auto ended = left < V{1.f};
		if (any(ended)) [[unlikely]] {
			go_on(c, s, ended);
		}
		if (any(max(max(s.gate, s.release_gate), s.fade_gate) >= V{0.f})) [[unlikely]] {
			count_gates(c, s, m);
		}
	}

	/// @brief One sample over V: f32 for one copy, Pack<f32, N> for one per lane.
	template <class V>
	[[nodiscard]] [[gnu::always_inline]] static V step(const CoefficientsT<V>& /*c*/, const EmptyBlock& /*b*/,
	                                                   StateT<V>& s) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		s.b = s.b + s.c;
		s.v = s.b + (s.v * s.a);
		return s.v;
	}

	/// @brief step4's bound (look_ahead_kernel): its levels no further from the run's map stepped in double than the
	/// exact steps are, plus 2^-18. Not 2^-18 against the steps themselves: with a slope near 1 the steps keep every
	/// rounding through a run (to 3.6e-6 over 128 samples), which the closed form, rounding once a group, does not.
	/// A run starts from its level anchored on the curve (prepare_run), so neither error outlives a run, except
	/// through a gate or a fade that starts from the level reached.
	static constexpr f32 kLookAheadBound = 0x1p-18f;

	/// @brief A run's map over four samples, built after its prepare_run (look_ahead): v at sample k of a group is
	/// a^k·v + S_k·b + R_k·c, with S_k = Σ_{i<k} a^i and R_k = Σ_{j=1..k} j·a^(k−j), b taken before the group.
	struct LookAhead {
		Pack<f32, 4> powers{}; ///< Lane k − 1: a^k.
		Pack<f32, 4> sums{};   ///< Lane k − 1: S_k.
		Pack<f32, 4> rc{};     ///< Lane k − 1: R_k·c.
	};

	/// @brief The look-ahead form of the run @p s is in (its map, after prepare_run), computed in double and rounded
	/// once per value.
	[[nodiscard]] static LookAhead look_ahead(const State& s) {
		const auto a = static_cast<double>(s.a);
		const auto c = static_cast<double>(s.c);
		std::array<double, 4> power{};
		std::array<double, 4> sum{};
		std::array<double, 4> r{};
		double p = 1.;   // a^(k−1)
		double acc = 0.; // S_(k−1)
		double rk = 0.;  // R_(k−1)
		for (std::size_t k = 0; k < 4; ++k) {
			acc += p;                                   // S_k = S_(k−1) + a^(k−1)
			rk = (rk * a) + static_cast<double>(k + 1); // R_k = a·R_(k−1) + k
			p *= a;
			power[k] = p;
			sum[k] = acc;
			r[k] = rk * c;
		}
		const auto f = [](double v) { return static_cast<f32>(v); };
		return {.powers = Pack<f32, 4>::of(f(power[0]), f(power[1]), f(power[2]), f(power[3])),
		        .sums = Pack<f32, 4>::of(f(sum[0]), f(sum[1]), f(sum[2]), f(sum[3])),
		        .rc = Pack<f32, 4>::of(f(r[0]), f(r[1]), f(r[2]), f(r[3]))};
	}

	/// @brief Four samples of the run @p l describes, from @p s: their levels, @p s's level the last of them and its
	/// offset moved by four exact steps' adds, so only the level carries the closed form's rounding.
	[[nodiscard]] [[gnu::always_inline]] static Pack<f32, 4> step4(const LookAhead& l, State& s) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		using P = Pack<f32, 4>;
		const P v = ((l.powers * P{s.v}) + (l.sums * P{s.b})) + l.rc;
		s.b = s.b + s.c;
		s.b = s.b + s.c;
		s.b = s.b + s.c;
		s.b = s.b + s.c;
		s.v = v.get(3);
		return v;
	}

private:
	/// A countdown with no gate pending.
	static constexpr f32 kIdle = -1.f;

	/// Arms @p countdown for @p offset samples on, keeping a pending one that is due sooner.
	static void arm(f32& countdown, uint32_t offset) {
		const auto samples = static_cast<f32>(std::min<uint32_t>(offset, 1U << 24));
		if (countdown < 0.f || samples < countdown) {
			countdown = samples;
		}
	}

	/// Lane @p l enters segment 0 from @p from: a gate-on's, at the level there is or the restart's.
	template <class V>
	static void start(const CoefficientsT<V>& c, StateT<V>& s, std::size_t l, f32 from) {
		put_lane(s.gap_left, l, 0.f);
		enter(c, s, l, 0.f, from, 0.f);
	}
	/// Lane @p l enters its release from @p from, when its program has one and it is in a stage that is not it.
	template <class V>
	static void release(const CoefficientsT<V>& c, StateT<V>& s, std::size_t l, f32 from) {
		const f32 r = lane_of(c.release, l);
		const f32 index = lane_of(s.index, l);
		if (stages::releases(r, index, lane_of(s.fades, l) > 0.f)) {
			put_lane(s.gap_left, l, 0.f);
			enter(c, s, l, r, from, 0.f);
		}
	}
	/// Lane @p l 's gates due now, from the level @p level: on (from the restart level when the program has one), then
	/// off; each fired gate goes idle. The step's map is untouched, so a run already set keeps it.
	template <class V>
	[[gnu::noinline]] static void fire_due(const CoefficientsT<V>& c, StateT<V>& s, std::size_t l, f32 level) {
		const bool on = lane_of(s.gate, l) == 0.f;
		const bool off = lane_of(s.release_gate, l) == 0.f;
		const bool fading = lane_of(s.fade_gate, l) == 0.f;
		if (on) {
			put_lane(s.gate, l, kIdle);
			level = stages::start_level(lane_of(c.restart, l), level);
			start(c, s, l, level);
		}
		if (off) {
			put_lane(s.release_gate, l, kIdle);
			release(c, s, l, level);
		}
		if (fading) {
			put_lane(s.fade_gate, l, kIdle);
			enter_fade(s, l, level, lane_of(s.fade_length, l));
		}
		if (on || off || fading) {
			put_lane(s.v, l, level); // the level the next run starts from, until it anchors its own
		}
	}
	/// The pending gates counted down by a run of @p m samples; a gate due at its end fires there, from the level the
	/// run's map leaves (replayed as the step steps it).
	template <class V>
	[[gnu::noinline]] static void count_gates(const CoefficientsT<V>& c, StateT<V>& s, std::size_t m) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		const auto samples = static_cast<f32>(m);
		for (std::size_t l = 0; l < detail::kLanes<V>; ++l) {
			bool due = false;
			for (V* countdown : {&s.gate, &s.release_gate, &s.fade_gate}) {
				if (const f32 left = lane_of(*countdown, l); left >= 0.f) {
					put_lane(*countdown, l, left - samples);
					due = due || left - samples == 0.f;
				}
			}
			if (due) {
				f32 v = lane_of(s.v, l);
				f32 b = lane_of(s.b, l);
				const f32 a = lane_of(s.a, l);
				const f32 gain = lane_of(s.c, l);
				for (std::size_t i = 0; i < m; ++i) {
					b = b + gain;
					v = b + (v * a);
				}
				// fire_due writes the level to v: put the run's own start back, which its loop steps from
				const f32 run_start = lane_of(s.v, l);
				fire_due(c, s, l, v);
				put_lane(s.v, l, run_start);
			}
		}
	}

	/// The most a curve bends, in octaves: past it nothing of the stage but its first sample is heard, and 2^curve
	/// leaves a float's range.
	static constexpr f32 kMostOctaves = 24.f;
	/// The longest a slew or a fade is, in samples.
	static constexpr f32 kLongest = 67108864.f; // 2^26
	/// The octaves a slew may cover in a run, past which nothing of the way is left.
	static constexpr f32 kAllOctaves = 64.f;

	/// @p length, or a sample where it is less or no number.
	[[nodiscard]] static f32 at_least_a_sample(f32 length) { return length >= 1.f ? length : 1.f; }
	/// @p curve within kMostOctaves; a line where it is no number, or so near 0 that its arithmetic would be.
	[[nodiscard]] static f32 a_curve(f32 curve) {
		if (curve > kLineOctaves || curve < -kLineOctaves) {
			return std::clamp(curve, -kMostOctaves, kMostOctaves);
		}
		return 0.f;
	}
	/// @p index, or kOff where it is no segment's.
	[[nodiscard]] static f32 an_index(f32 index) {
		return index >= 0.f && index < static_cast<f32>(kMaxSegments) ? index : kOff;
	}

	/// The index of a fade, which is no segment of a program.
	static constexpr f32 kFading = static_cast<f32>(kMaxSegments);
	/// The pieces a fade's cosine is drawn in.
	static constexpr f32 kFadePieces = 16.f;
	/// The octaves (times ln 2) a run may cover and its map be quadratic: its error is under 2^-17 of the stage.
	static constexpr f32 kGentle = 0.02f;
	/// A curve that bends less than this takes runs its quadratic covers: its affine's asymptote is far off, and
	/// rounds.
	static constexpr f32 kNearLine = 0.15f;
	/// What a run near a line covers of it: a quadratic is off by the run's fall times this squared over six.
	static constexpr f32 kNearLineRun = 0.012f;
	/// A stage under this length whose curve grows (k below 0) takes runs of at most kGrowingRun: its affine's slope is
	/// over 1, so rounding grows with it.
	static constexpr f32 kGrowingLength = 1000.f;
	static constexpr f32 kGrowingRun = 32.f;
	/// The samples a gap is closed over.
	static constexpr f32 kGapSamples = 32.f;
	/// A gap under this is the arithmetic's own.
	static constexpr f32 kNoGap = 0x1p-18f;
	/// The samples to a slew's arrival past which they are not counted.
	static constexpr f32 kFarSlew = 4096.f;
	/// 1 / n for a gap of n samples left.
	static constexpr std::array<f32, 33> kReciprocals = [] {
		std::array<f32, 33> reciprocals{};
		for (std::size_t n = 1; n < reciprocals.size(); ++n) {
			reciprocals[n] = 1.f / static_cast<f32>(n);
		}
		return reciprocals;
	}();

	/// The maps of the lanes that are on no curve: a level going back to its own in a line, a slew, a fade.
	/// @param before Each lane's level at its last sample.
	template <class V>
	[[gnu::noinline]] static void off_curve(StateT<V>& s, V samples, V rest, V before) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		if (const auto closing = s.gap_left > V{0.f}; any(closing)) {
			// A line from the level to where the curve is when the gap is closed, or to the stage's target if that is
			// first
			const V then = max(rest - (s.gap_left * s.inverse), V{0.f});
			const auto curved = abs(s.scale) > V{0.f};
			const V aim = s.target + ((s.from - s.target) * select(curved, exp2m1(s.curve * then) * s.scale, then));
			s.a = select(closing, V{1.f}, s.a);
			s.b = select(closing, (aim - before) * gather(kReciprocals.data(), s.gap_left), s.b);
			s.c = select(closing, V{0.f}, s.c);
			s.v = select(closing, before, s.v);
			s.gap_left = max(s.gap_left - samples, V{0.f});
		}
		if (const auto slews = s.slew > V{0.f}; any(slews)) {
			const V span = (s.from - s.target) + s.under;
			const auto curved = s.decrement > V{0.f};
			// Along a curve: what each sample leaves of the way to the target. In a line: a step, or what is left
			const V curvature = (span * s.decrement) * s.decrement;
			const auto gentle = (s.decrement * samples) < V{kGentle};
			const V most = select(span > V{0.f}, s.slew_inverse, V{0.f} - s.slew_inverse);
			const V step = select(abs(span) > s.slew_inverse, most, span);
			const V a = select(curved, select(gentle, V{1.f}, V{1.f} - s.rate), V{1.f});
			const V b = select(
			    curved, select(gentle, V{0.f} - ((span * s.decrement) + (curvature * V{0.5f})), s.target * s.rate),
			    V{0.f} - step);
			const V c = select(curved, select(gentle, curvature, V{0.f}), V{0.f});
			s.a = select(slews, a, s.a);
			s.b = select(slews, b, s.b);
			s.c = select(slews, c, s.c);
			s.v = select(slews, s.from, s.v);
			// The level at the run's end, in two floats
			const V gone = V{0.f} - exp2m1(V{0.f} - min((s.curve * s.slew_inverse) * samples, V{kAllOctaves}));
			const V moved = (V{0.f} - select(curved, span * gone, step * samples)) + s.under;
			const V from = s.from + moved;
			const V under = moved - (from - s.from);
			const auto lands = abs(span) <= s.slew_inverse;
			const auto line = select(curved, V{0.f}, V{1.f}) > V{0.f};
			const V at = select(line, select(lands, s.target, from), from);
			s.under = select(slews, select(abs(at - s.target) > V{0.f}, under, V{0.f}), s.under);
			s.from = select(slews, at, s.from);
			// A line's arrival is a run's end
			const V left = min(abs(at - s.target) * s.slew, V{kFarSlew});
			const V whole = max(trunc_nonnegative(left), V{1.f});
			s.most = select(slews, select(line, select(left > V{0.f}, whole, V{kForever}), s.most), s.most);
		}
		if (const auto fading = s.fades > V{0.f}; any(fading)) {
			const V step = samples * s.inverse;
			const V end = max(rest - step, V{0.f});
			const V v0 = s.from * cosine(rest);
			const V v1 = s.from * cosine(end);
			const V middle = s.from * cosine(max(rest - (step * V{0.5f}), V{0.f}));
			const V reciprocal{1.f / lane_of(samples, 0)};
			const V curvature = (((v1 - middle) - (middle - v0)) * V{4.f}) * (reciprocal * reciprocal);
			const V slope = (v1 - v0) * reciprocal;
			s.a = select(fading, V{1.f}, s.a);
			s.b = select(fading, slope - (curvature * ((samples + V{1.f}) * V{0.5f})), s.b);
			s.c = select(fading, curvature, s.c);
			s.v = select(fading, v0, s.v);
		}
	}

	/// 0.5 + 0.5·cos(pi·x) where @p rest of it, 1 - x, is left: the square of the sine of pi/2 of it.
	template <class V>
	[[nodiscard]] [[gnu::always_inline]] static V cosine(V rest) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		const V u = rest * V{std::numbers::pi_v<f32> * 0.5f};
		const V u2 = u * u;
		// The sine's series to the eleventh power
		V p{-2.5052108e-8f};
		p = (p * u2) + V{2.7557319e-6f};
		p = (p * u2) + V{-1.9841270e-4f};
		p = (p * u2) + V{8.3333333e-3f};
		p = (p * u2) + V{-0.16666667f};
		const V sine = u + (u * (u2 * p));
		return sine * sine;
	}

	/// Whether lane @p l 's comparison held.
	[[nodiscard]] [[gnu::always_inline]] static bool held(bool m, std::size_t /*l*/) { return m; }
	template <std::size_t N>
	[[nodiscard]] [[gnu::always_inline]] static bool held(Mask<N> m, std::size_t l) {
		return m.get(l);
	}

	/// Takes up a running stage's settings where they changed, its phase kept.
	template <class V>
	[[gnu::always_inline]] static void follow_settings(const CoefficientsT<V>& c, StateT<V>& s) {
		for (std::size_t l = 0; l < detail::kLanes<V>; ++l) {
			const uint32_t at = detail::lane_bits(s.at, l);
			if (at == kNowhere) {
				continue;
			}
			const Segment<V>& g = c.segments[at];
			// Compared as bits: a float compare's flags stall the integer side
			const uint32_t slew = detail::lane_bits(s.slew, l);
			const uint32_t length = slew == 0 ? detail::lane_bits(g.length, l) ^ detail::lane_bits(s.length, l)
			                                  : std::bit_cast<uint32_t>(slew_length(g, s, l)) ^ slew;
			if (((detail::lane_bits(g.target, l) ^ detail::lane_bits(s.target, l))
			     | (detail::lane_bits(g.curve, l) ^ detail::lane_bits(s.curve, l)) | length)
			    != 0) [[unlikely]] {
				take_up(c, s, l, lane_of(s.index, l));
			}
		}
	}

	/// Lane @p l 's running stage, segment @p i, with its settings as they are now, from where its phase is: ended, if
	/// no sample of it is left. What the level is then off its curve is the gap.
	template <class V>
	[[gnu::noinline]] static void take_up(const CoefficientsT<V>& c, StateT<V>& s, std::size_t l, f32 i) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		const f32 before = lane_of(s.length, l);
		load(c, s, l, i);
		if (lane_of(s.slew, l) > 0.f) {
			return; // a slew goes on from its level
		}
		if (const f32 hi = lane_of(s.hi, l); hi < 0.f) {
			// Starting between samples: that fraction of one, whatever the length
			put_lane(s.hi, l, (hi * before) * lane_of(s.inverse, l));
		}
		const f32 rest = (1.f - lane_of(s.hi, l)) - lane_of(s.lo, l);
		const f32 left = rest * lane_of(s.length, l);
		if (left < 1.f) {
			const Segment<V>& g = c.segments[static_cast<std::size_t>(i)];
			enter(c, s, l, lane_of(g.next, l), lane_of(s.target, l), 0.f - left);
		}
		const f32 gap = lane_of(s.v, l) - curve_level(s, l);
		const bool closes = gap > kNoGap || gap < -kNoGap;
		put_lane(s.gap_left, l, closes ? kGapSamples : 0.f);
	}

	/// The most samples a run of a stage takes: to be asked again each sample for a line's slew, whose arrival the next
	/// run counts to; what its quadratic covers for a curve near a line; kGrowingRun for a short stage whose curve
	/// grows.
	[[nodiscard]] static f32 most_of(bool follows, f32 curve, f32 length) {
		if (follows) {
			return curve > 0.f ? kForever : 1.f;
		}
		if (const f32 bend = std::fabs(curve) * std::numbers::ln2_v<f32>; bend > 0.f && bend < kNearLine) {
			return std::max(1.f, std::floor((kNearLineRun / bend) * length));
		}
		return curve < 0.f && length < kGrowingLength ? kGrowingRun : kForever;
	}

	/// The length lane @p l slews over: up to its target, or down to it.
	template <class V>
	[[nodiscard, gnu::always_inline]] static f32 slew_length(const Segment<V>& g, const StateT<V>& s, std::size_t l) {
		return lane_of(g.target, l) > lane_of(s.from, l) ? lane_of(g.length, l) : lane_of(g.fall, l);
	}

	/// The level lane @p l 's curve gives at its phase.
	template <class V>
	[[nodiscard]] static f32 curve_level(const StateT<V>& s, std::size_t l) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		const f32 rest = (1.f - lane_of(s.hi, l)) - lane_of(s.lo, l);
		const f32 scale = lane_of(s.scale, l);
		const f32 shape = scale == 0.f ? rest : exp2m1(lane_of(s.curve, l) * rest) * scale;
		const f32 target = lane_of(s.target, l);
		return target + ((lane_of(s.from, l) - target) * shape);
	}

	/// Segment @p i of lane @p l as its running stage: its settings and what is computed from them.
	template <class V>
	[[gnu::noinline]] static void load(const CoefficientsT<V>& c, StateT<V>& s, std::size_t l, f32 i) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		const auto k = static_cast<std::size_t>(i);
		assert(k < kMaxSegments);
		const Segment<V>& g = c.segments[k];
		const f32 target = lane_of(g.target, l);
		const f32 curve = lane_of(g.curve, l);
		const bool follows = lane_of(g.follow, l) > 0.5f;
		const f32 slew = follows ? slew_length(g, s, l) : 0.f;
		put_lane(s.slew, l, slew);
		put_lane(s.slew_inverse, l, follows ? 1.f / slew : 0.f);
		put_lane(s.fades, l, 0.f);
		const f32 length = follows ? kForever : lane_of(g.length, l);
		const bool forever = length == kForever;
		const f32 inverse = forever ? 0.f : 1.f / length;
		put_lane(s.index, l, i);
		put_lane(s.at, l, std::bit_cast<f32>(static_cast<uint32_t>(k)));
		put_lane(s.target, l, target);
		put_lane(s.length, l, length);
		put_lane(s.inverse, l, inverse);
		put_lane(s.curve, l, curve);
		put_lane(s.scale, l, forever ? 0.f : curve_scale(curve));
		// A slew's along its own length; in a line where its curve is 0 or less
		const f32 octaves = follows ? (curve > 0.f ? curve : 0.f) * lane_of(s.slew_inverse, l) : curve * inverse;
		put_lane(s.decrement, l, octaves * std::numbers::ln2_v<f32>);
		put_lane(s.rate, l, 0.f - exp2m1(0.f - octaves));
		put_lane(s.most, l, most_of(follows, curve, length));
		if (forever && !follows) {
			put_lane(s.from, l, target);
		}
	}

	/// Enters segment @p i of lane @p l from the level @p from, the last sample @p position samples into it: over -1,
	/// so that the next is in it.
	template <class V>
	[[gnu::noinline]] static void enter(const CoefficientsT<V>& c, StateT<V>& s, std::size_t l, f32 i, f32 from,
	                                    f32 position) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		// A program whose segments lead to each other with nothing left of any comes to rest
		for (std::size_t passed = 0; passed <= kMaxSegments; ++passed) {
			put_lane(s.lo, l, 0.f);
			if (i < 0.f) {
				rest(s, l);
				return;
			}
			load(c, s, l, i);
			const Segment<V>& g = c.segments[static_cast<std::size_t>(i)];
			const f32 target = lane_of(s.target, l);
			const f32 length = lane_of(s.length, l);
			if (length == kForever) {
				put_lane(s.hi, l, 0.f);
				if (lane_of(g.follow, l) > 0.5f) {
					put_lane(s.from, l, from);
					put_lane(s.under, l, 0.f);
					load(c, s, l, i); // its direction, from here
				}
				return;
			}
			const stages::Entry e = stages::entry(lane_of(g.resume, l) > 0.5f, from, target, lane_of(s.curve, l),
			                                      length, lane_of(s.inverse, l), position);
			put_lane(s.lo, l, e.lo);
			put_lane(s.from, l, e.from);
			put_lane(s.hi, l, e.hi);
			if (e.left >= 1.f) {
				return;
			}
			// Nothing of it is left for a sample: on to the next
			position = 0.f - e.left;
			from = e.end;
			i = lane_of(g.next, l);
		}
		rest(s, l);
	}

	/// Lane @p l at rest: at 0, or on its way there in what is left of a gap.
	template <class V>
	static void rest(StateT<V>& s, std::size_t l) {
		const State resting{};
		put_lane(s.hi, l, resting.hi);
		put_lane(s.lo, l, resting.lo);
		put_lane(s.from, l, resting.from);
		put_lane(s.target, l, resting.target);
		put_lane(s.length, l, resting.length);
		put_lane(s.inverse, l, resting.inverse);
		put_lane(s.curve, l, resting.curve);
		put_lane(s.scale, l, resting.scale);
		put_lane(s.decrement, l, resting.decrement);
		put_lane(s.rate, l, resting.rate);
		put_lane(s.most, l, resting.most);
		put_lane(s.slew, l, resting.slew);
		put_lane(s.slew_inverse, l, resting.slew_inverse);
		put_lane(s.under, l, resting.under);
		put_lane(s.fades, l, resting.fades);
		put_lane(s.index, l, resting.index);
		put_lane(s.at, l, resting.at);
	}

	/// Lane @p l fades to 0 from @p level over @p length samples, as @ref fade says; at rest it is left alone.
	template <class V>
	static void enter_fade(StateT<V>& s, std::size_t l, f32 level, f32 length) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		length = std::min(at_least_a_sample(length), kLongest);
		const f32 left = ((1.f - lane_of(s.hi, l)) - lane_of(s.lo, l)) * lane_of(s.length, l);
		if (lane_of(s.index, l) < 0.f || (lane_of(s.fades, l) > 0.f && left <= length)) {
			return;
		}
		rest(s, l);
		put_lane(s.gap_left, l, 0.f);
		put_lane(s.index, l, kFading);
		put_lane(s.fades, l, 1.f);
		put_lane(s.from, l, level);
		put_lane(s.length, l, length);
		put_lane(s.inverse, l, 1.f / length);
		put_lane(s.most, l, length < kFadePieces ? 1.f : trunc_nonnegative(length * (1.f / kFadePieces)));
	}

	/// Each lane whose stage ends with this run enters its next.
	template <class V, class M>
	[[gnu::noinline]] static void go_on(const CoefficientsT<V>& c, StateT<V>& s, M ended) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		for (std::size_t l = 0; l < detail::kLanes<V>; ++l) {
			if (held(ended, l)) {
				const f32 left = ((1.f - lane_of(s.hi, l)) - lane_of(s.lo, l)) * lane_of(s.length, l);
				const f32 index = lane_of(s.index, l);
				const f32 next = index == kFading ? kOff : lane_of(c.segments[static_cast<std::size_t>(index)].next, l);
				enter(c, s, l, next, lane_of(s.target, l), 0.f - left);
			}
		}
	}
};

static_assert(generator_kernel<Envelope>);
static_assert(poly_kernel<Envelope>);
static_assert(runs_kernel<Envelope>);
static_assert(look_ahead_kernel<Envelope>);

} // namespace deluge::dsp::fp
