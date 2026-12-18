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
		return pulse ? reading.waves->pulse_triangle.at(triangle() >> 1) << 4 : 0;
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
	/// @p end less this (both in a table's range)
	[[nodiscard]] Position from(uint32_t end) const {
		return fraction == 0.f ? Position{end - whole, 0.f} : Position{end - whole - 1, 1.f - fraction};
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
		// The entries run 0 to 2047 and back (or, ring flipped, back then up): along the saw, mirrored halves of one
		// running sum
		const RunningSums& sums = waves.pulse_triangle;
		const Integral half = integrate(sums, {2048, 0.f});
		if (!ring) {
			return at.past(2048) ? half + half - integrate(sums, at.from(4096)) : integrate(sums, at);
		}
		const Position over{at.whole - 2048, at.fraction};
		return at.past(2048) ? half + integrate(sums, over) : half - integrate(sums, at.from(2048));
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

/// @p W's output integrated over the stretch of phase from @p from to @p to (under a cycle, maybe across its wrap)
template <Wave W>
Integral integrate_stretch(const CombinedWaves& waves, uint32_t from, uint32_t to, uint32_t pulse_width, bool ring) {
	const Integral end = integrate_high<W>(waves, Position::of(to), pulse_width, ring);
	const Integral start = integrate_high<W>(waves, Position::of(from), pulse_width, ring);
	if (to >= from) {
		return end - start;
	}
	return integrate_high<W>(waves, {4096, 0.f}, pulse_width, ring) - start + end
	       - integrate_high<W>(waves, {0, 0.f}, pulse_width, ring);
}

/// One oscillator's block into @p samples: [0] is the sample held from the last block, then the block's, all less
/// the DC and in the 12 bits' units. Its own phases into @p phases_out, if wanted
template <Wave W>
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
	if constexpr (!rings(W)) {
		ring = nullptr;
	}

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
			const CombinedWaves& waves = *reading.waves;
			Integral sum{};
			if (restarted) {
				sum = integrate_stretch<W>(waves, previous, at_restart, pulse_width, ring_bit != 0)
				      + integrate_stretch<W>(waves, 0, phase, pulse_width, ring_bit != 0);
			}
			else if (flipped) {
				sum = integrate_stretch<W>(waves, previous, at_flip, pulse_width, ring_before != 0)
				      + integrate_stretch<W>(waves, at_flip, phase, pulse_width, ring_bit != 0);
			}
			else {
				sum = integrate_stretch<W>(waves, previous, phase, pulse_width, ring_bit != 0);
			}
			value = sum.value() * per_stretch;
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
		return render_one<Wave::PULSE_TRIANGLE>(setup, sync, ring, phases_out, samples, n);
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

void render_piece(const std::array<const OscillatorSetup*, 2>& oscillators, bool sync, int32_t* out, int32_t n,
                  Output output, Scratch& scratch) {
	const OscillatorSetup* first = oscillators[0];
	const OscillatorSetup* second = oscillators[1];
	bool add = output == Output::ADD;

	// Oscillator 0 is never restarted, so its phases are its own: made up front if oscillator 1 reads them
	Master master{};
	const bool second_reads_first = first != nullptr && second != nullptr && (sync || second->ring);
	if (second_reads_first) {
		const uint32_t start = first->state->phase;
		uint32_t* const phases = scratch.phases[0].data();
		for (int32_t i = 0; i < n; i++) {
			phases[i] = start + (static_cast<uint32_t>(i) + 1) * first->increment;
		}
		master = {.phases = scratch.phases[0].data(),
		          .before = start,
		          .reciprocal = first->increment != 0 ? 1.f / static_cast<float>(first->increment) : 0.f};
	}

	// Then oscillator 1, which oscillator 0's ring may read
	Master modulator{};
	const bool first_reads_second = first != nullptr && second != nullptr && first->ring;
	if (second != nullptr) {
		const uint32_t before = second->state->phase;
		render_wave(*second, (second_reads_first && sync) ? &master : nullptr,
		            (second_reads_first && second->ring) ? &master : nullptr,
		            first_reads_second ? scratch.phases[1].data() : nullptr, scratch.samples.data(), n);
		modulator = {.phases = scratch.phases[1].data(),
		             .before = before,
		             .reciprocal = second->increment != 0 ? 1.f / static_cast<float>(second->increment) : 0.f};
		if (heard(*second)) {
			mix(*second, scratch.samples.data(), out, n, add);
			add = true;
		}
	}
	if (first != nullptr) {
		render_wave(*first, nullptr, first_reads_second ? &modulator : nullptr, nullptr, scratch.samples.data(), n);
		if (heard(*first)) {
			mix(*first, scratch.samples.data(), out, n, add);
			add = true;
		}
	}
	if (!add) {
		std::fill_n(out, n, 0); // nothing heard, and told to overwrite
	}
}

} // namespace

void render_pair(const std::array<const OscillatorSetup*, 2>& oscillators, bool sync, std::span<int32_t> out,
                 Output output, Scratch& scratch) {
	// A block past kMaxBlock goes in pieces, each oscillator's gain ramp split between them
	const auto total = static_cast<int32_t>(out.size());
	for (int32_t done = 0; done < total;) {
		const int32_t n = std::min<int32_t>(static_cast<int32_t>(kMaxBlock), total - done);
		if (n == total) {
			render_piece(oscillators, sync, out.data(), n, output, scratch);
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
		render_piece(pointers, sync, out.data() + done, n, output, scratch);
		done += n;
	}
}

} // namespace deluge::dsp::fixed::sid
