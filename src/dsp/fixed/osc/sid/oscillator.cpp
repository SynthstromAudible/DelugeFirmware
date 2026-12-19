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

#include "dsp/fixed/osc/sid/oscillator.h"

#include "dsp/fixed/osc/analog/driver.h"
#include "dsp/fixed/osc/analog/warps/sync.h"
#include "dsp/fixed/osc/sid/cores.h"
#include <algorithm>

namespace deluge::dsp::fixed::sid {

namespace {

constexpr uint32_t kTopBit = 0x80000000u;

/// Another oscillator's phases this block, as a sync master or ring modulator reads them
struct Master {
	const uint32_t* phases; ///< At each sample
	uint32_t before;        ///< At the sample before the block
	float reciprocal;       ///< 1 / its increment, for when in a sample its top bit changed

	[[nodiscard]] uint32_t at(int32_t i) const { return i == 0 ? before : phases[i - 1]; }
};

/// The noise register stepped @p steps times (each step shifts in bit 22 xor bit 17, as the chip does). Up to 5 at
/// once: the bits shifted in are then all from bits that were there before
inline uint32_t step_noise(uint32_t noise, uint32_t steps) {
	while (steps != 0) {
		const uint32_t k = std::min<uint32_t>(steps, 5);
		const uint32_t in = ((noise >> (23 - k)) ^ (noise >> (18 - k))) & ((1u << k) - 1);
		noise = ((noise << k) | in) & 0x7FFFFF;
		steps -= k;
	}
	return noise;
}

/// How often the noise register steps from @p from to @p to (a stretch of under a cycle): each time the accumulator's
/// bit 19, the phase's bit 27, rises
inline uint32_t noise_steps(uint32_t from, uint32_t to) {
	return (((to + 0x08000000u) >> 28) - ((from + 0x08000000u) >> 28)) & 15;
}

/// The noise wave: 8 bits of the register (the chip's 22, 20, 16, 13, 11, 7, 4, 2) at the output's top 8
inline uint32_t noise_output(uint32_t noise) {
	return ((noise & 0x400000) >> 11) | ((noise & 0x100000) >> 10) | ((noise & 0x010000) >> 7)
	       | ((noise & 0x002000) >> 5) | ((noise & 0x000800) >> 4) | ((noise & 0x000080) >> 1)
	       | ((noise & 0x000010) << 1) | ((noise & 0x000004) << 2);
}

/// What a wave reads for one sample, but its phase
struct Reading {
	const CombinedWaves* waves;
	uint32_t pulse_edge; ///< The pulse width as a phase: the pulse is high from here
	uint32_t noise;
};

/// @p W's 12-bit output at phase @p phase, with @p ring_bit the ring modulator's top bit (0 without one)
template <Wave W>
[[gnu::always_inline]] inline uint32_t output(uint32_t phase, uint32_t ring_bit, const Reading& reading) {
	const auto triangle = [&] {
		const uint32_t folded = ((phase ^ ring_bit) & kTopBit) != 0 ? ~phase : phase;
		return (folded >> 19) & 0xFFF;
	};
	const uint32_t saw = phase >> 20;
	const bool pulse = phase >= reading.pulse_edge;
	if constexpr (W == Wave::TRIANGLE) {
		return triangle();
	}
	else if constexpr (W == Wave::SAW) {
		return saw;
	}
	else if constexpr (W == Wave::PULSE) {
		return pulse ? 0xFFF : 0;
	}
	else if constexpr (W == Wave::NOISE) {
		return noise_output(reading.noise);
	}
	else if constexpr (W == Wave::SAW_TRIANGLE) {
		return reading.waves->saw_triangle.at(saw) << 4;
	}
	else if constexpr (W == Wave::PULSE_TRIANGLE) {
		return pulse ? reading.waves->pulse_triangle.at((phase ^ ring_bit) >> 20) << 4 : 0;
	}
	else if constexpr (W == Wave::PULSE_SAW) {
		return pulse ? reading.waves->pulse_saw.at(saw) << 4 : 0;
	}
	else {
		return pulse ? reading.waves->pulse_saw_triangle.at(saw) << 4 : 0;
	}
}

// ---- A combined wave's average over a stretch of phase ----
//
// A combined wave is read from a sampled table, whose fine detail (spikes a position of 4096 wide) a sample read at a
// single phase would catch now and then, as a click. So band limited, each sample is instead the wave's average over
// the stretch of phase since the last: its integral's difference over that stretch's length (first order
// antiderivative antialiasing). That smooths the wrap, the pulse's edge, a sync's restart and a ring's flip too, all
// as one, so these waves take no polyBLEP.

/// An integral of the 8-bit entries: whole entries exactly, and a fraction of one, so the difference of two close
/// together keeps its precision
struct Integral {
	int32_t whole;
	float part;

	friend Integral operator+(Integral a, Integral b) { return {a.whole + b.whole, a.part + b.part}; }
	friend Integral operator-(Integral a, Integral b) { return {a.whole - b.whole, a.part - b.part}; }
	[[nodiscard]] float value() const { return static_cast<float>(whole) + part; }
};

/// A place in a cycle in saw positions: a whole one (0 to 4096, the cycle's end) and a fraction of the next
struct Position {
	uint32_t whole;
	float fraction;

	static Position of(uint32_t phase) {
		return {.whole = phase >> 20, .fraction = static_cast<float>(phase & 0xFFFFF) * 0x1p-20f};
	}
	[[nodiscard]] bool past(uint32_t at) const { return whole > at || (whole == at && fraction > 0.f); }
};

/// The entries of @p sums integrated from 0 to @p at
Integral integrate(const RunningSums& sums, Position at) {
	const auto whole = static_cast<int32_t>(sums.before(at.whole));
	return {whole, at.fraction == 0.f ? 0.f : at.fraction * static_cast<float>(sums.at(at.whole))};
}

/// @p W's entries integrated along the saw from 0 to @p at, with the ring flipping the triangle or not. The pulse
/// isn't in it (integrate_high() takes the pulse in)
template <Wave W>
Integral integrate_wave(const CombinedWaves& waves, Position at, bool ring) {
	if constexpr (W == Wave::PULSE_TRIANGLE) {
		// Ring flipped, the cycle read from half way: its second half, then its first
		const RunningSums& sums = waves.pulse_triangle;
		if (!ring) {
			return integrate(sums, at);
		}
		const Integral half = integrate(sums, {2048, 0.f});
		return at.past(2048) ? integrate(sums, {4096, 0.f}) - half + integrate(sums, {at.whole - 2048, at.fraction})
		                     : integrate(sums, {at.whole + 2048, at.fraction}) - half;
	}
	else if constexpr (W == Wave::SAW_TRIANGLE) {
		return integrate(waves.saw_triangle, at);
	}
	else if constexpr (W == Wave::PULSE_SAW) {
		return integrate(waves.pulse_saw, at);
	}
	else {
		return integrate(waves.pulse_saw_triangle, at);
	}
}

/// @p W's output (in entries) integrated from 0 to @p at, the pulse taken in: nothing below the pulse width
template <Wave W>
Integral integrate_high(const CombinedWaves& waves, Position at, uint32_t pulse_width, bool ring) {
	if constexpr (has_pulse(W)) {
		if (!at.past(pulse_width)) {
			at = {pulse_width, 0.f};
		}
	}
	return integrate_wave<W>(waves, at, ring);
}

/// @p W's integral over a whole cycle into @p out: [0] unringed, then [1] ringed if @p both. Out of line, so that
/// the call it's skipped in doesn't change how the other waves' loops are compiled
template <Wave W>
[[gnu::noinline]] void integrate_whole_cycle(const CombinedWaves& waves, uint32_t pulse_width, bool both,
                                             Integral* out) {
	for (int r = 0; r < (both ? 2 : 1); r++) {
		out[r] = integrate_high<W>(waves, {4096, 0.f}, pulse_width, r != 0)
		         - integrate_high<W>(waves, {0, 0.f}, pulse_width, r != 0);
	}
}

/// One oscillator's block into @p samples: [0] is the sample held from the last block, then the block's, all less
/// the DC and in the 12 bits' units. Its own phases into @p phases_out, if wanted. With @p kRinged false, @p ring is
/// ignored, and the loop keeps none of its checks
template <Wave W, bool kRinged = rings(W)>
void render_one(const OscillatorSetup& setup, const Master* sync, const Master* ring, uint32_t* phases_out,
                float* samples, int32_t n) {
	OscillatorState& state = *setup.state;
	const uint32_t increment = setup.increment;
	const float reciprocal = increment != 0 ? 1.f / static_cast<float>(increment) : 0.f;
	const bool band_limit = setup.band_limit && W != Wave::NOISE;
	// A combined wave averages instead, while it moves: its integral, in entries, over the stretch's length
	const bool average = is_combined(W) && band_limit && increment != 0;
	const float per_stretch = 0x1p24f * reciprocal; // 16 (an entry's 12 bits) · 2^20 (a position's phase) / increment
	const float mean = wave_mean(W, setup.chip, setup.pulse_width);
	const uint32_t pulse_width = setup.pulse_width & 0xFFF;
	Reading reading{.waves = &combined_waves(setup.chip), .pulse_edge = pulse_width << 20, .noise = state.noise};
	if constexpr (!kRinged) {
		ring = nullptr;
	}

	// A combined wave's average over each stretch is its integral's difference across it. Each stretch starts where
	// the last ended, so the integral there, read for the last, is carried over rather than read again: a stretch's
	// two ends cost one read
	const CombinedWaves& table = *reading.waves;
	auto integral_at = [&](uint32_t at_phase, bool ringed) {
		return integrate_high<W>(table, Position::of(at_phase), pulse_width, ringed);
	};
	// The integral over a whole cycle, for a stretch across the wrap: as the ring flips the triangle or not. On its
	// own ramp, an oscillator's stretches cross the wrap only if its phase wraps in this call, and never ringed: most
	// of the Deluge's calls are short, and a low note's cycle spans many of them
	Integral whole_cycle[2]{};
	if constexpr (is_combined(W)) {
		const bool own_ramp = sync == nullptr && ring == nullptr;
		const bool wraps =
		    static_cast<uint64_t>(state.phase) + (static_cast<uint64_t>(increment) * static_cast<uint32_t>(n))
		    > 0xFFFFFFFFull;
		if (average && (wraps || !own_ramp)) {
			integrate_whole_cycle<W>(table, pulse_width, !own_ramp, whole_cycle);
		}
	}
	Integral carried{};
	uint32_t carried_phase = 0;
	bool carried_ring = false;
	bool carrying = false;
	// The integral over the stretch of phase from @p from to @p to (under a cycle, maybe across its wrap)
	auto stretch = [&](uint32_t from, uint32_t to, bool ringed) {
		const Integral start =
		    (carrying && from == carried_phase && ringed == carried_ring) ? carried : integral_at(from, ringed);
		const Integral end = integral_at(to, ringed);
		carried = end;
		carried_phase = to;
		carried_ring = ringed;
		carrying = true;
		return to >= from ? end - start : whole_cycle[ringed ? 1 : 0] - start + end;
	};

	// The noise's output, which changes only when its register steps: at a low note, not for many samples
	uint32_t noise_bits = state.noise;
	uint32_t noise_value = noise_output(state.noise);

	samples[0] = state.held;
	uint32_t phase = state.phase;
	for (int32_t i = 0; i < n; i++) {
		const uint32_t previous = phase;
		phase += increment;
		const uint32_t ring_bit = ring != nullptr ? ring->at(i + 1) & kTopBit : 0;
		const uint32_t ring_before = ring != nullptr ? ring->at(i) & kTopBit : 0;

		// A sync's restart: the master's top bit rose, @p restart_since samples ago
		bool restarted = false;
		uint32_t at_restart = 0;
		float restart_since = 0.f;
		if (sync != nullptr) {
			const uint32_t master = sync->at(i + 1);
			if ((sync->at(i) & kTopBit) == 0 && (master & kTopBit) != 0) [[unlikely]] {
				restart_since = static_cast<float>(master - kTopBit) * sync->reciprocal;
				const uint32_t run =
				    std::min(static_cast<uint32_t>(restart_since * static_cast<float>(increment)), increment);
				at_restart = phase - run;
				phase = run;
				restarted = true;
			}
		}

		if constexpr (W == Wave::NOISE) {
			reading.noise = restarted ? step_noise(step_noise(reading.noise, noise_steps(previous, at_restart)),
			                                       noise_steps(0, phase))
			                          : step_noise(reading.noise, noise_steps(previous, phase));
		}

		// A ring's flip: the modulator's top bit rose (at half its cycle) or fell (at its wrap, or its restart)
		const bool flipped = ring_bit != ring_before;
		float flip_since = 0.f;
		uint32_t at_flip = 0;
		if (flipped) [[unlikely]] {
			flip_since = static_cast<float>(ring->at(i + 1) - ring_bit) * ring->reciprocal;
			at_flip = phase - static_cast<uint32_t>(flip_since * static_cast<float>(increment));
		}

		float value;
		if (average) {
			Integral sum{};
			if (restarted) {
				sum = stretch(previous, at_restart, ring_bit != 0);
				sum = sum + stretch(0, phase, ring_bit != 0);
			}
			else if (flipped) {
				sum = stretch(previous, at_flip, ring_before != 0);
				sum = sum + stretch(at_flip, phase, ring_bit != 0);
			}
			else {
				sum = stretch(previous, phase, ring_bit != 0);
			}
			value = sum.value() * per_stretch;
		}
		else if constexpr (W == Wave::NOISE) {
			if (reading.noise != noise_bits) {
				noise_bits = reading.noise;
				noise_value = noise_output(noise_bits);
			}
			value = static_cast<float>(noise_value);
		}
		else {
			value = static_cast<float>(output<W>(phase, ring_bit, reading));
		}

		// The polyBLEP: each jump between the last sample and this one, @p since samples before this one (0 to 1),
		// corrects the sample before it and this one
		float after = 0.f;
		if (band_limit && !is_combined(W)) {
			const auto jump = [&](int32_t size, float since) {
				const float d = std::clamp(since, 0.f, 1.f);
				const float jump_size = static_cast<float>(size);
				samples[i] += jump_size * 0.5f * d * d;
				after -= jump_size * 0.5f * (1.f - d) * (1.f - d);
			};
			const auto difference = [&](uint32_t to_phase, uint32_t to_ring, uint32_t from_phase, uint32_t from_ring) {
				return static_cast<int32_t>(output<W>(to_phase, to_ring, reading))
				       - static_cast<int32_t>(output<W>(from_phase, from_ring, reading));
			};
			// The wave's own jumps from @p from to @p to (under a cycle), @p later samples before this one at @p to
			const auto own_jumps = [&](uint32_t from, uint32_t to, float later) {
				if constexpr (W != Wave::TRIANGLE) { // (the triangle only turns)
					const uint32_t length = to - from;
					if (to < length) [[unlikely]] { // the wrap
						jump(difference(0, ring_bit, 0xFFFFFFFFu, ring_bit),
						     static_cast<float>(to) * reciprocal + later);
					}
					if constexpr (has_pulse(W)) {
						const uint32_t edge = reading.pulse_edge;
						if (edge != 0 && to - edge < length) [[unlikely]] { // the pulse rising
							jump(difference(edge, ring_bit, edge - 1, ring_bit),
							     static_cast<float>(to - edge) * reciprocal + later);
						}
					}
				}
			};
			if (restarted) {
				own_jumps(previous, at_restart, restart_since);
				jump(difference(0, ring_bit, at_restart, ring_bit), restart_since);
				own_jumps(0, phase, 0.f);
			}
			else {
				own_jumps(previous, phase, 0.f);
			}
			if (flipped) {
				jump(difference(at_flip, ring_bit, at_flip, ring_before), flip_since);
			}
		}

		samples[i + 1] = value - mean + after;
		if (phases_out != nullptr) {
			phases_out[i] = phase;
		}
	}
	state.phase = phase;
	state.noise = reading.noise;
	state.held = samples[n];
}

void render_wave(const OscillatorSetup& setup, const Master* sync, const Master* ring, uint32_t* phases_out,
                 float* samples, int32_t n) {
	switch (setup.wave) {
	case Wave::TRIANGLE:
		return render_one<Wave::TRIANGLE>(setup, sync, ring, phases_out, samples, n);
	case Wave::SAW:
		return render_one<Wave::SAW>(setup, sync, ring, phases_out, samples, n);
	case Wave::PULSE:
		return render_one<Wave::PULSE>(setup, sync, ring, phases_out, samples, n);
	case Wave::NOISE:
		return render_one<Wave::NOISE>(setup, sync, ring, phases_out, samples, n);
	case Wave::SAW_TRIANGLE:
		return render_one<Wave::SAW_TRIANGLE>(setup, sync, ring, phases_out, samples, n);
	case Wave::PULSE_TRIANGLE:
		// Without a ring, on a loop of its own: the ring's checks in every sample cost it a fifth
		return ring != nullptr ? render_one<Wave::PULSE_TRIANGLE, true>(setup, sync, ring, phases_out, samples, n)
		                       : render_one<Wave::PULSE_TRIANGLE, false>(setup, sync, ring, phases_out, samples, n);
	case Wave::PULSE_SAW:
		return render_one<Wave::PULSE_SAW>(setup, sync, ring, phases_out, samples, n);
	case Wave::PULSE_SAW_TRIANGLE:
		return render_one<Wave::PULSE_SAW_TRIANGLE>(setup, sync, ring, phases_out, samples, n);
	}
}

/// @p samples (render_one()'s, the held one first) at their ramped gain into @p out
void mix(const OscillatorSetup& setup, const float* samples, int32_t* out, int32_t n, bool add) {
	constexpr float kScale = 1.f / 2048.f; // the 12 bits' half range to ±1
	const float start = setup.gain_start * kScale;
	const float step = (setup.gain_end - setup.gain_start) * kScale / static_cast<float>(n);
	for (int32_t i = 0; i < n; i++) {
		const auto value = static_cast<int32_t>(samples[i] * (start + step * static_cast<float>(i)));
		out[i] = add ? out[i] + value : value;
	}
}

bool heard(const OscillatorSetup& setup) {
	return setup.gain_start != 0.f || setup.gain_end != 0.f;
}

// ---- The plain waves, through the complex engine's driver ----

/// Another oscillator's phase before the block and its increment: a sync master or ring modulator rendered by the
/// driver, which is only a ramp, so where its top bit changes is known before the block
struct Ramp {
	uint32_t phase;
	uint32_t increment;
};

/// A ring's flips on core @p C (the triangle): the output's sign follows the modulator's top bit, as the chip's
/// ring flips the triangle there. Each output sample is multiplied by its ±1 (analog::Multiplied), the band limiting
/// corrections included, and each flip, a jump of twice the wave where it flipped, gets a polyBLEP of its own.
///
/// By output sample, one sample late: output sample j is the core's sample j − 1, read where the modulator was at
/// phase + j · increment (the held sample, j = 0, where it was before the block)
class RingFlips {
public:
	RingFlips(const Ramp& modulator, int32_t n, float* multipliers) : modulator_{modulator}, multipliers_{multipliers} {
		// The top bit as the sign: 1.0f's bits with the phase's top bit, 4 samples at a time, past n to the next 4 and
		// one more (the sample after the block, for a correction held for it)
		const analog::Vec4<uint32_t> step{modulator.increment * 4};
		analog::Vec4<uint32_t> phases =
		    analog::Vec4<uint32_t>{modulator.phase}.MultiplyAdd(analog::Vec4<uint32_t>::Iota(0), modulator.increment);
		const analog::Vec4<uint32_t> top{0x80000000u};
		const analog::Vec4<uint32_t> one{0x3F800000u};
		for (int32_t j = 0; j <= n; j += 4) {
			((phases & top) | one).As<float>().StoreTo(multipliers + j);
			phases = phases + step;
		}
	}
	[[nodiscard]] const float* multipliers() const { return multipliers_; }

	/// The flips' polyBLEPs, after the block's rendered into @p out at @p gain, for core @p C read from @p carrier
	/// (its phase before the block) at @p increment. One on the core's last sample goes into @p held, which goes out
	/// next block multiplied by the sign after the block: so it's taken back to the core's own sign first
	template <analog::OscillatorCore C>
	void band_limit(const typename C::Coeffs& coeffs, uint32_t carrier, uint32_t increment, int32_t* out, int32_t n,
	                analog::OutputGain gain, float& held) const {
		if (modulator_.increment == 0) {
			return; // never flips
		}
		const analog::Vec4<float> per = analog::driver_internal::reciprocals(modulator_.increment, 1u);
		const float reciprocal = analog::scalar_lane<0>(per);
		const uint32_t per_increment = analog::driver_internal::per_increment_estimate(per);
		auto add = [&](int32_t sample, float value) {
			const int32_t at = sample + 1; // where it went out
			if (at >= n) {
				held += value * multipliers_[n];
				return;
			}
			out[at] += static_cast<int32_t>(value * gain.at(at));
		};
		for (const uint32_t edge : {0u, 0x80000000u}) {
			// Past 0 the top bit's clear, the sign +; past half way, −
			const float after = edge == 0 ? 1.f : -1.f;
			analog::driver_internal::for_each_crossing(
			    n, modulator_.phase, edge, modulator_.increment, per_increment, [&](int32_t k, uint32_t past) {
				    const float t = std::min(static_cast<float>(past) * reciprocal, 1.f);
				    // The carrier where the modulator flipped, t of a sample before sample k's read
				    const uint32_t at_flip = carrier + (static_cast<uint32_t>(k + 1) * increment)
				                             - static_cast<uint32_t>(t * static_cast<float>(increment));
				    const float jump = 2.f * after * C::at(coeffs, at_flip);
				    const float u = 1.f - t;
				    add(k - 1, 0.5f * jump * t * t);
				    add(k, -0.5f * jump * u * u);
			    });
		}
	}

private:
	Ramp modulator_;
	float* multipliers_;
};

/// One oscillator's block by core @p C into @p out: on its own ramp, restarted where @p sync's top bit rises, or
/// flipped by @p ring's (not both: the caller sends those to render_wave()). Its state moves on as render_wave()'s
/// does: the phase it read its last sample at, and that sample, held
template <analog::OscillatorCore C>
void render_core(const OscillatorSetup& setup, const Ramp* sync, const Ramp* ring, int32_t* out, int32_t n, bool add,
                 Scratch& scratch) {
	OscillatorState& state = *setup.state;
	const uint32_t pulse_width = setup.pulse_width & 0xFFF;
	const analog::BlockParams params = core_params(pulse_width, wave_mean(setup.wave, setup.chip, pulse_width));
	const analog::OutputGain gain =
	    analog::OutputGain::from({setup.gain_start, setup.gain_end}, 1.f / static_cast<float>(n));
	const uint32_t carrier = state.phase;
	analog::UnitState unit{.phase = state.phase, .read_phase = state.phase, .held = state.held};
	auto render = [&](auto& source) {
		if (add) {
			analog::render_unit_into<C, true>(out, n, setup.increment, params, gain, setup.band_limit, source, unit);
		}
		else {
			analog::render_unit_into<C, false>(out, n, setup.increment, params, gain, setup.band_limit, source, unit);
		}
	};
	// Only the triangle rings (rings()): the saw and pulse never take this path, so are built without it
	bool ringed = false;
	if constexpr (std::is_same_v<C, TriangleCore>) {
		if (ring != nullptr) {
			const RingFlips flips{*ring, n, scratch.multipliers.data()};
			analog::Multiplied source{flips.multipliers()};
			render(source);
			if (setup.band_limit) {
				flips.band_limit<C>(C::coeffs(params), carrier, setup.increment, out, n, gain, unit.held);
			}
			ringed = true;
		}
	}
	if (ringed) {
		// Rendered above
	}
	else if (sync != nullptr) {
		// The chip restarts as the master's top bit rises; the driver's sync, as its phase wraps: so the master's
		// phase is taken half a cycle on
		const analog::UnitState master = analog::UnitState::starting_at(sync->phase + kTopBit);
		analog::SyncedPhase source{n, master, sync->increment, unit.phase, setup.increment};
		render(source);
	}
	else {
		analog::PlainRamp source;
		render(source);
	}
	state.phase = unit.phase;
	state.held = unit.held;
}

/// render_core() for @p setup's wave (has_core())
void render_by_core(const OscillatorSetup& setup, const Ramp* sync, const Ramp* ring, int32_t* out, int32_t n, bool add,
                    Scratch& scratch) {
	switch (setup.wave) {
	case Wave::SAW:
		return render_core<SawCore>(setup, sync, ring, out, n, add, scratch);
	case Wave::PULSE:
		return render_core<PulseCore>(setup, sync, ring, out, n, add, scratch);
	default:
		return render_core<TriangleCore>(setup, sync, ring, out, n, add, scratch);
	}
}

/// A ramp's phases this block into @p phases, for render_wave()'s sync or ring, and a Master reading them
Master ramp_master(const Ramp& ramp, uint32_t* phases, int32_t n) {
	for (int32_t i = 0; i < n; i++) {
		phases[i] = ramp.phase + ((static_cast<uint32_t>(i) + 1) * ramp.increment);
	}
	return {.phases = phases,
	        .before = ramp.phase,
	        .reciprocal = ramp.increment != 0 ? 1.f / static_cast<float>(ramp.increment) : 0.f};
}

// NOLINTNEXTLINE(readability-function-cognitive-complexity)
void render_piece(const std::array<const OscillatorSetup*, 2>& oscillators, bool sync, int32_t* out, int32_t n,
                  Output output, Scratch& scratch) {
	const OscillatorSetup* first = oscillators[0];
	const OscillatorSetup* second = oscillators[1];
	bool add = output == Output::ADD;

	// Oscillator 1 may read oscillator 0 (its sync master, or its ring modulator), and oscillator 0 oscillator 1 (its
	// ring modulator). Oscillator 0 is never restarted, so it's always a ramp; oscillator 1 is one unless it's synced
	const bool second_reads_first = first != nullptr && second != nullptr && (sync || second->ring);
	const bool first_reads_second = first != nullptr && second != nullptr && first->ring;
	const bool second_synced = second_reads_first && sync;
	const Ramp first_ramp = first != nullptr ? Ramp{first->state->phase, first->increment} : Ramp{};
	const Ramp second_ramp = second != nullptr ? Ramp{second->state->phase, second->increment} : Ramp{};

	// Which a core renders. Not oscillator 1 both synced and ringed (the driver's sources do one or the other), nor a
	// ring from a synced oscillator 1 (it's no ramp then): render_wave() takes those, and the synced oscillator 1
	// then too, as only it records the phases such a ring reads
	const bool ring_from_synced = first_reads_second && second_synced;
	const bool second_by_core = second != nullptr && has_core(second->wave)
	                            && !(second_synced && second_reads_first && second->ring) && !ring_from_synced;
	const bool first_by_core = first != nullptr && has_core(first->wave) && !ring_from_synced;

	// Oscillator 1 first, as oscillator 0's ring may read its phases from before the block
	if (second != nullptr) {
		const Ramp* sync_by = second_synced ? &first_ramp : nullptr;
		const Ramp* ring_by = (second_reads_first && second->ring) ? &first_ramp : nullptr;
		if (second_by_core && !heard(*second) && sync_by == nullptr) {
			// Not heard and on its own ramp: only its phase moves (for oscillator 0's ring, next block)
			second->state->phase += second->increment * static_cast<uint32_t>(n);
			second->state->held = 0.f;
		}
		else if (second_by_core) {
			render_by_core(*second, sync_by, ring_by, out, n, add, scratch);
			add = true;
		}
		else {
			Master master{};
			if (second_reads_first) {
				master = ramp_master(first_ramp, scratch.phases[0].data(), n);
			}
			render_wave(*second, sync_by != nullptr ? &master : nullptr, ring_by != nullptr ? &master : nullptr,
			            ring_from_synced ? scratch.phases[1].data() : nullptr, scratch.samples.data(), n);
			if (heard(*second)) {
				mix(*second, scratch.samples.data(), out, n, add);
				add = true;
			}
		}
	}

	if (first != nullptr) {
		const Ramp* ring_by = first_reads_second ? &second_ramp : nullptr;
		if (first_by_core && !heard(*first)) {
			first->state->phase += first->increment * static_cast<uint32_t>(n);
			first->state->held = 0.f;
		}
		else if (first_by_core) {
			render_by_core(*first, nullptr, ring_by, out, n, add, scratch);
			add = true;
		}
		else {
			Master modulator{};
			if (first_reads_second) {
				if (ring_from_synced) {
					// Oscillator 1's phases as render_wave() recorded them, restarts and all
					modulator = {.phases = scratch.phases[1].data(),
					             .before = second_ramp.phase,
					             .reciprocal =
					                 second->increment != 0 ? 1.f / static_cast<float>(second->increment) : 0.f};
				}
				else {
					modulator = ramp_master(second_ramp, scratch.phases[1].data(), n);
				}
			}
			render_wave(*first, nullptr, first_reads_second ? &modulator : nullptr, nullptr, scratch.samples.data(), n);
			if (heard(*first)) {
				mix(*first, scratch.samples.data(), out, n, add);
				add = true;
			}
		}
	}
	if (!add) {
		std::fill_n(out, n, 0); // nothing heard, and told to overwrite
	}
}

/// render_piece() into @p out, which has room for exactly @p n: the driver writes its last vector whole, past n, so a
/// piece whose length isn't a multiple of 4 is rendered into the scratch, with room, and copied over
void render_piece_exactly(const std::array<const OscillatorSetup*, 2>& oscillators, bool sync, int32_t* out, int32_t n,
                          Output output, Scratch& scratch) {
	if ((n & 3) == 0) {
		render_piece(oscillators, sync, out, n, output, scratch);
		return;
	}
	int32_t* const padded = scratch.padded.data();
	if (output == Output::ADD) {
		std::copy_n(out, n, padded);
	}
	render_piece(oscillators, sync, padded, n, output, scratch);
	std::copy_n(padded, n, out);
}

} // namespace

void render_pair(const std::array<const OscillatorSetup*, 2>& oscillators, bool sync, std::span<int32_t> out,
                 Output output, Scratch& scratch) {
	// A block past kMaxBlock goes in pieces, each oscillator's gain ramp split between them
	const auto total = static_cast<int32_t>(out.size());
	for (int32_t done = 0; done < total;) {
		const int32_t n = std::min<int32_t>(static_cast<int32_t>(kMaxBlock), total - done);
		if (n == total) {
			render_piece_exactly(oscillators, sync, out.data(), n, output, scratch);
			return;
		}
		std::array<OscillatorSetup, 2> pieces{};
		std::array<const OscillatorSetup*, 2> pointers{};
		for (size_t s = 0; s < 2; s++) {
			if (oscillators[s] != nullptr) {
				pieces[s] = *oscillators[s];
				const float span = oscillators[s]->gain_end - oscillators[s]->gain_start;
				pieces[s].gain_start =
				    oscillators[s]->gain_start + span * static_cast<float>(done) / static_cast<float>(total);
				pieces[s].gain_end =
				    oscillators[s]->gain_start + span * static_cast<float>(done + n) / static_cast<float>(total);
				pointers[s] = &pieces[s];
			}
		}
		render_piece_exactly(pointers, sync, out.data() + done, n, output, scratch);
		done += n;
	}
}

} // namespace deluge::dsp::fixed::sid
