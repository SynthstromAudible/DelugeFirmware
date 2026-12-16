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

#include <algorithm>
#include <array>
#include <cstdint>
#include <span>

/// @file
/// @brief fp::BandpassTrioT: three resonant band-passes around a centre, spread apart and warbled, stereo.
/// @details Written for next and main at once, so it includes nothing of either: its lanes and their math come in
/// through L, the lanes policy. next's is bandpass_trio_pack.h (dsp::Pack and the fp:: math); main's is its own
/// (GCC's vector types and NEON). Keep this file identical on both.
///
/// L provides:
/// - `V4`, `V2`: four and two f32 lanes.
/// - `splat4(f)`, `splat2(f)`, `make4(a, b, c, d)`, `lane(v, i)`.
/// - `load2(l, r)` → {*l, *r}; `store2(v, l, r)`: *l = v0, *r = v1 (a sample of each channel, straight to and from
///   memory, so no lane passes through a core register).
/// - `dup(V2 x)` → {x0, x1, x0, x1}; `fold(V4 x)` → {x0 + x2, x1 + x3}; `pairs(V4 x)` → {x0, x0, x1, x1};
///   `third(V4 x)` → {x2, x2}.
/// - `exp2(V4)`, `tan_pi(V4)` (fc clamped to (0, 0.49]), `reciprocal(V4)`.
/// - `tick(a1, a2, a3, ic1, ic2, x)` over V4 and V2: one trapezoidal SVF step, its band-pass (v1) returned.
namespace deluge::dsp::fp {

#ifdef __clang__
#define DELUGE_TRIO_EXACT _Pragma("clang fp contract(off) reassociate(off) reciprocal(off)")
#else
#define DELUGE_TRIO_EXACT
#endif

/// @brief The trio's fixed shape: what its four knobs reach.
namespace trio {
/// Coefficients and the movement are voiced every this many samples, and ramp linearly per sample between.
inline constexpr uint32_t kRun = 32;
/// The outer bands sit up to this many octaves either side of the centre.
inline constexpr float kMaxSpreadOctaves = 3.f;
/// Full movement scales each band's warbler (±1) to this many octaves (movement² of it below). The warbler swings
/// less the faster it runs: at full movement's rate it peaks about a third of the way out, about ±1.5 octaves.
inline constexpr float kMaxMovementOctaves = 4.5f;
/// Resonance runs Q over this many octaves up from kLowestQ.
inline constexpr float kResonanceOctaves = 7.f;
/// Q at no resonance (k = 2); full resonance is kLowestQ · 2^kResonanceOctaves = 64.
inline constexpr float kLowestQ = 0.5f;
/// The movement's slowest and fastest rate, Hz: rate = kSlowestHz + kRateSpanHz · movement².
inline constexpr float kSlowestHz = 0.1f;
inline constexpr float kRateSpanHz = 3.4f;
/// The sum's level: 1/√3, so three coincident bands (no spread) peak about as one band with spread does.
inline constexpr float kOutputGain = 0.57735027f;
/// Each band's warbler rate as a multiple of the movement's rate (incommensurate, so the three never lock), and where
/// each band's warbler starts in its cycle (so the three don't take their first targets together).
inline constexpr std::array<float, 3> kWarbleRatio{1.f, 1.21f, 0.83f};
inline constexpr std::array<float, 3> kWarblePhase{0.f, 0.33f, 0.67f};
/// The render block the firmware's Warbler LFO is stepped at, in samples, which sets how fast its spring swings (it
/// steps once a block). The trio's warblers swing as one stepped at this block (the firmware's largest) would.
inline constexpr float kWarbleBlock = 128.f;
} // namespace trio

/// @brief Three band-passes (low, centre, high) over both channels, their sum out.
/// @details Each band is the trapezoidal SVF's band-pass (the gains as fp::Svf::terms forms them), its input scaled by
/// √k so a band's peak gain is √Q (on the input, not the output: one two-lane multiply for all six, and a resonance
/// change rings out at the level it rang in at): raising the resonance narrows the bands and rings them without
/// changing a broadband input's level much. Low and high sit @ref Settings::spread octaves either side of the centre;
/// @ref Settings::movement swings each band's frequency by its own warbler (the firmware's Warbler LFO shape: a spring
/// toward a fresh random target each cycle, each band at its own rate and on its own targets).
///
/// Lanes: {L·low, R·low, L·centre, R·centre} in a V4 and {L·high, R·high} in a V2, so six filters fill one and a half
/// registers, both channels share each band's coefficients, and the output is a two-lane fold, no horizontal sum.
/// Coefficients are voiced every trio::kRun samples (the movement and a block's knob glide moving at that rate) and
/// step linearly per sample between, landing exactly on each voicing.
template <class L>
class BandpassTrioT {
	using V4 = typename L::V4;
	using V2 = typename L::V2;

public:
	/// @brief What the owner sets, once a block; a change glides across the block.
	struct Settings {
		float pitch = 0.f;      ///< The centre band, octaves from 440 Hz.
		float spread = 0.35f;   ///< [0, 1]: the outer bands sit spread · kMaxSpreadOctaves octaves from the centre.
		float resonance = 0.5f; ///< [0, 1]: Q = kLowestQ · 2^(resonance · kResonanceOctaves).
		float movement = 0.f;   ///< [0, 1]: the warble's depth and rate together.
		bool operator==(const Settings&) const = default;
	};

	/// @brief Takes @p sample_rate (Hz) and resets.
	void configure(float sample_rate) {
		DELUGE_TRIO_EXACT
		reference_ = 440.f / sample_rate;
		inverse_rate_ = 1.f / sample_rate;
		reset();
	}

	/// @brief Silences the filters and restarts the movement; the next block takes its settings at once.
	void reset() {
		silence();
		warble_phase_ = trio::kWarblePhase;
		held_ = {};
		speed_ = {};
		random_ = 0x9E3779B9U;
		for (float& to : target_) {
			to = draw();
		}
		fresh_ = true;
	}

	/// @brief Silences the filters only: the movement runs on and the coefficients glide on (what an owner does when
	/// its tail has died away).
	void silence() {
		ic1_ = L::splat4(0.f);
		ic2_ = L::splat4(0.f);
		ic1h_ = L::splat2(0.f);
		ic2h_ = L::splat2(0.f);
	}

	/// @brief Renders @p in_left and @p in_right into @p out_left and @p out_right (each may be its input), all
	/// @p in_left's size, gliding from the last block's settings to @p settings.
	void render(const Settings& settings, std::span<const float> in_left, std::span<const float> in_right,
	            std::span<float> out_left, std::span<float> out_right) {
		DELUGE_TRIO_EXACT
		const auto n = static_cast<uint32_t>(in_left.size());
		if (n == 0) {
			return;
		}
		if (fresh_) {
			last_ = settings;
			now_ = voice(settings);
			fresh_ = false;
		}
		const Settings from = last_;
		const uint32_t runs = (n + trio::kRun - 1) / trio::kRun;
		for (uint32_t r = 0; r < runs; ++r) {
			const uint32_t at = r * trio::kRun;
			const uint32_t count = std::min(trio::kRun, n - at);
			const Settings here = r + 1 == runs ? settings : between(from, settings, r + 1, runs);
			advance(count, here.movement);
			const Coefficients target = voice(here);
			const float inv =
			    count == trio::kRun ? 1.f / static_cast<float>(trio::kRun) : 1.f / static_cast<float>(count);
			const Coefficients step = target.minus(now_, inv);
			run(step, in_left.subspan(at, count), in_right.subspan(at, count), out_left.subspan(at, count),
			    out_right.subspan(at, count));
			now_ = target;
		}
		last_ = settings;
	}

private:
	/// The three SVF gains of each register's bands, and the input gain (both channels) ahead of all six.
	struct Coefficients {
		V4 a1;
		V4 a2;
		V4 a3;
		V2 a1h;
		V2 a2h;
		V2 a3h;
		V2 gain;
		/// (this − @p from) · @p inv, gain by gain: the per-sample step from @p from to this.
		[[nodiscard]] Coefficients minus(const Coefficients& from, float inv) const {
			DELUGE_TRIO_EXACT
			const V4 i4 = L::splat4(inv);
			const V2 i2 = L::splat2(inv);
			return {(a1 - from.a1) * i4,   (a2 - from.a2) * i4,   (a3 - from.a3) * i4,    (a1h - from.a1h) * i2,
			        (a2h - from.a2h) * i2, (a3h - from.a3h) * i2, (gain - from.gain) * i2};
		}
	};

	/// @return @p from moved @p k of @p parts towards @p to, knob by knob.
	[[nodiscard]] static Settings between(const Settings& from, const Settings& to, uint32_t k, uint32_t parts) {
		DELUGE_TRIO_EXACT
		const float t = static_cast<float>(k) / static_cast<float>(parts);
		return {.pitch = from.pitch + ((to.pitch - from.pitch) * t),
		        .spread = from.spread + ((to.spread - from.spread) * t),
		        .resonance = from.resonance + ((to.resonance - from.resonance) * t),
		        .movement = from.movement + ((to.movement - from.movement) * t)};
	}

	/// The next uniform draw in [−1, 1] (xorshift32, shifts 13, 17, 5).
	float draw() {
		DELUGE_TRIO_EXACT
		random_ ^= random_ << 13U;
		random_ ^= random_ >> 17U;
		random_ ^= random_ << 5U;
		return static_cast<float>(static_cast<int32_t>(random_)) * 0x1p-31F;
	}

	/// Steps each band's warbler @p samples on at @p movement's rate: the firmware's Warbler LFO (lfo_wave::Warbler on
	/// next, LFO::warble on main) in float. Its phase runs at twice the rate and takes a fresh target, from rest, each
	/// time it wraps; the speed gains the distance to the target (saturated to full scale) times the rate / 128 a
	/// sample, spread over the block it is stepped at (trio::kWarbleBlock); the held value saturates at the rails.
	/// Stepped a run at a time, which is the same swing: a run's step is a small part of the spring's period.
	void advance(uint32_t samples, float movement) {
		DELUGE_TRIO_EXACT
		const float rate = trio::kSlowestHz + (trio::kRateSpanHz * (movement * movement));
		const float n = static_cast<float>(samples);
		const float cycles = rate * (n * inverse_rate_); // the movement's cycles over the run
		// The spring's pull on the speed (a sample) over the run, per unit of distance: (rate / sample rate) / 128 a
		// sample, over the block's length, the run's length of samples
		const float pull = (rate * inverse_rate_) * n * (1.f / (128.f * trio::kWarbleBlock));
		for (std::size_t b = 0; b < 3; ++b) {
			float p = warble_phase_[b] + (2.f * cycles * trio::kWarbleRatio[b]);
			if (p >= 1.f) {
				p = p - 1.f;
				target_[b] = draw();
				speed_[b] = 0.f;
			}
			warble_phase_[b] = p;
			const float distance = std::clamp(target_[b] - held_[b], -1.f, 1.f);
			speed_[b] = speed_[b] + (distance * (pull * trio::kWarbleRatio[b]));
			held_[b] = std::clamp(held_[b] + (speed_[b] * n), -1.f, 1.f);
		}
	}

	/// Each band's warble now, in [−1, 1].
	[[nodiscard]] V4 warble() const { return L::make4(held_[0], held_[1], held_[2], 0.f); }

	/// The coefficients for @p s at the movement's present position.
	[[nodiscard]] Coefficients voice(const Settings& s) const {
		DELUGE_TRIO_EXACT
		const float offset = s.spread * trio::kMaxSpreadOctaves;
		const float depth = trio::kMaxMovementOctaves * (s.movement * s.movement);
		// Lane 3 carries the resonance through the same exp2: 2^(−resonance · octaves / 2) = √(k/2)
		const V4 base =
		    L::make4(s.pitch - offset, s.pitch, s.pitch + offset, s.resonance * (-0.5f * trio::kResonanceOctaves));
		const V4 octaves = base + (warble() * L::make4(depth, depth, depth, 0.f));
		const V4 power = L::exp2(octaves);
		const float root = L::lane(power, 3);
		const float k = (root * root) * (1.f / trio::kLowestQ);      // 1/Q = 2^(−resonance · octaves) / kLowestQ
		const float gain = root * (1.41421356f * trio::kOutputGain); // √k · the output gain (√(1/kLowestQ) = √2)
		const V4 g = L::tan_pi(power * L::splat4(reference_));
		const V4 a1 = L::reciprocal(L::splat4(1.f) + (g * (g + L::splat4(k))));
		const V4 a2 = g * a1;
		const V4 a3 = g * a2;
		return {.a1 = L::pairs(a1),
		        .a2 = L::pairs(a2),
		        .a3 = L::pairs(a3),
		        .a1h = L::third(a1),
		        .a2h = L::third(a2),
		        .a3h = L::third(a3),
		        .gain = L::splat2(gain)};
	}

	/// One run: the six filters stepped per sample, their coefficients advancing by @p step.
	void run(const Coefficients& step, std::span<const float> in_left, std::span<const float> in_right,
	         std::span<float> out_left, std::span<float> out_right) {
		DELUGE_TRIO_EXACT
		Coefficients c = now_;
		V4 ic1 = ic1_;
		V4 ic2 = ic2_;
		V2 ic1h = ic1h_;
		V2 ic2h = ic2h_;
		const std::size_t count = in_left.size();
		for (std::size_t i = 0; i < count; ++i) {
			const V2 x = L::load2(&in_left[i], &in_right[i]) * c.gain;
			const V4 low_centre = L::tick(c.a1, c.a2, c.a3, ic1, ic2, L::dup(x));
			const V2 high = L::tick(c.a1h, c.a2h, c.a3h, ic1h, ic2h, x);
			const V2 y = L::fold(low_centre) + high;
			L::store2(y, &out_left[i], &out_right[i]);
			c.a1 = c.a1 + step.a1;
			c.a2 = c.a2 + step.a2;
			c.a3 = c.a3 + step.a3;
			c.a1h = c.a1h + step.a1h;
			c.a2h = c.a2h + step.a2h;
			c.a3h = c.a3h + step.a3h;
			c.gain = c.gain + step.gain;
		}
		ic1_ = ic1;
		ic2_ = ic2;
		ic1h_ = ic1h;
		ic2h_ = ic2h;
	}

	float reference_ = 440.f / 44100.f; ///< 440 Hz as a fraction of the sample rate.
	float inverse_rate_ = 1.f / 44100.f;
	bool fresh_ = true;
	Settings last_{};
	Coefficients now_{};
	V4 ic1_{};
	V4 ic2_{};
	V2 ic1h_{};
	V2 ic2h_{};
	std::array<float, 3> warble_phase_ = trio::kWarblePhase; ///< Each warbler's phase, cycles.
	std::array<float, 3> held_{};                            ///< Each warbler's value, [−1, 1].
	std::array<float, 3> target_{};                          ///< What each springs toward.
	std::array<float, 3> speed_{};                           ///< Each one's speed, a sample.
	uint32_t random_ = 0x9E3779B9U;
};

#undef DELUGE_TRIO_EXACT

} // namespace deluge::dsp::fp
