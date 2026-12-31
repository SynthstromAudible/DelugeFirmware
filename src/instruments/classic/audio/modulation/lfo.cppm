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

/// @file
/// @brief Classic's LFO: a phase accumulator driving one of seven waves, a value a block.
export module deluge.instruments.classic.audio.modulation:lfo;

import std.compat;
import deluge.dsp.core;
import deluge.dsp.fixed.noise;
import deluge.dsp.fixed.bandlimited;
import deluge.dsp.fixed.osc;
import deluge.instruments.classic.types;

export namespace deluge::instruments::classic::audio::modulation {

/// The LFO's waves. Each reads a block (the phase where it starts, the wave's increment, its samples, whether a period
/// starts in it) and gives the block's value: the deterministic waves from the phase alone, the random ones from what
/// they carry between periods, drawing from the noise stream only where the owner says a period starts.
namespace lfo_wave {

/// @brief One block of a wave.
struct Block {
	dsp::UQ<32> phase{};        ///< Cycles, where the block starts.
	dsp::UQ<32> increment{};    ///< Cycles a sample: the wave's own (the warbler's is doubled).
	uint32_t samples = 0;       ///< The block's length; 0 for a note-on's read.
	bool period_starts = false; ///< A period starts in this block: the owner's period rule decides.

	/// @brief Where the block ends: the next block's phase.
	[[nodiscard]] constexpr dsp::UQ<32> end() const { return dsp::advanced(phase, increment, samples); }
};

/// @brief Whether the phase passes 2^32 within @p b, its end included.
[[nodiscard]] constexpr bool wraps(const Block& b) {
	return b.end() < b.phase;
}

/// @brief A draw from @p noise as a full-scale value.
[[nodiscard]] constexpr dsp::Q<31> random_value(dsp::fixed::Cong& noise) {
	return dsp::Q<31>::from_raw(static_cast<int32_t>(noise.next())); // Raw: a random word read as signed
}

/// @brief The phase read as a signed sweep from −1 to +1.
struct Saw {
	[[nodiscard]] static constexpr dsp::UQ<32> increment(dsp::UQ<32> configured) { return configured; }
	[[nodiscard]] static constexpr dsp::Q<31> value(dsp::UQ<32> phase) {
		return dsp::reinterpret_bits<dsp::Q<31>>(phase); // the phase read as signed
	}
};

/// @brief Full scale for the first half of the turn, −full scale for the second.
struct Square {
	[[nodiscard]] static constexpr dsp::UQ<32> increment(dsp::UQ<32> configured) { return configured; }
	[[nodiscard]] static constexpr dsp::Q<31> value(dsp::UQ<32> phase) {
		return dsp::Q<31>::from_raw(dsp::fixed::square(phase.raw(), 2147483648U)); // Raw: the table steps the word
	}
};

/// @brief The sine table at the phase.
struct Sine {
	[[nodiscard]] static constexpr dsp::UQ<32> increment(dsp::UQ<32> configured) { return configured; }
	[[nodiscard]] static constexpr dsp::Q<31> value(dsp::UQ<32> phase) {
		return dsp::Q<31>::from_raw(dsp::fixed::SineTable::value(phase.raw())); // Raw: the table reads the word
	}
};

/// @brief The phase folded into a triangle.
struct Triangle {
	[[nodiscard]] static constexpr dsp::UQ<32> increment(dsp::UQ<32> configured) { return configured; }
	[[nodiscard]] static constexpr dsp::Q<31> value(dsp::UQ<32> phase) {
		return dsp::Q<31>::from_raw(dsp::fixed::triangle(phase.raw())); // Raw: the fold is on the word
	}
};

/// @brief A fresh random value at each period's start, held until the next.
struct SampleHold {
	dsp::Q<31> held{};

	[[nodiscard]] static constexpr dsp::UQ<32> increment(dsp::UQ<32> configured) { return configured; }
	[[nodiscard]] constexpr dsp::Q<31> render(const Block& b, dsp::fixed::Cong& noise) {
		if (b.period_starts) {
			held = random_value(noise);
		}
		return held;
	}
};

/// @brief At each period's start a random step, biased home: the further from 0, the stronger the pull. From a
/// seated wave (held at 0) the step is a plain centred draw.
struct RandomWalk {
	/// A step spans ±kRange/2; full depth takes several.
	static constexpr uint32_t kRange = 0xFFFF'FFFFU / 20;
	dsp::Q<31> held{};

	[[nodiscard]] static constexpr dsp::UQ<32> increment(dsp::UQ<32> configured) { return configured; }
	[[nodiscard]] constexpr dsp::Q<31> render(const Block& b, dsp::fixed::Cong& noise) {
		if (b.period_starts) {
			// held / −16 is the homing bias: at +8·range the step is forced down, at 0 even, at −8·range up.
			// Raw: the step is an integer draw in the held value's units; the sum saturates
			const auto step = static_cast<int32_t>((held.raw() / -16) + (kRange / 2) - (noise.next() % kRange));
			held = add_sat(dsp::Q<31>::from_raw(step), held);
		}
		return held;
	}
};

/// @brief A smooth random curve: at twice the rate, a new target as each period ends; it filters its speed toward the
/// target (a second-order approach), so it eases out at both ends.
struct Warbler {
	dsp::Q<31> held{};
	dsp::Q<31> target{};
	dsp::Q<31> speed{}; ///< The held value's change a block, wrapping.

	/// @brief Twice the configured rate, wrapping as the word does.
	[[nodiscard]] static constexpr dsp::UQ<32> increment(dsp::UQ<32> configured) {
		return scale_shl_wrap<1>(configured);
	}
	[[nodiscard]] constexpr dsp::Q<31> render(const Block& b, dsp::fixed::Cong& noise) {
		if (wraps(b)) { // the warbler's own test: no draw at phase 0, and a block landing on 2^32 draws
			target = random_value(noise);
			speed = {};
		}
		// Saturating: a target more than full scale away is still the way to go
		const dsp::Q<31> distance = sub_sat(target, held);
		// The distance scaled by the increment's top 24 bits as a fraction: the speed's change a sample
		const dsp::Q<31> pull = mul(scale_shr_floor<8>(b.increment), distance);
		// Raw: the block's change is an integer multiple of the pull (|pull| < 2^24, at most 128 samples, so it stays
		// in 32 bits); the speed accumulates wrapping
		speed = add_wrap(speed, dsp::Q<31>::from_raw(static_cast<int32_t>(b.samples) * pull.raw()));
		held = add_sat(held, speed);
		return held;
	}
};

} // namespace lfo_wave

/// @brief One block an LFO renders.
struct LfoBlock {
	uint32_t samples = 0;                            ///< The block's length.
	types::LFOType shape = types::LFOType::Triangle; ///< The sound's shape now: a change re-seats the wave.
	dsp::UQ<32> increment{};                         ///< Cycles a sample, as configured (the warbler doubles it).
};

/// @brief The waves in LFOType's order, so the index is the type.
using LfoWave = std::variant<lfo_wave::Sine, lfo_wave::Triangle, lfo_wave::Square, lfo_wave::Saw, lfo_wave::SampleHold,
                             lfo_wave::RandomWalk, lfo_wave::Warbler>;

/// @brief A low-frequency oscillator: a phase in cycles driving one of the waves, a Q31 value a block. Plain state;
/// its owner gives each block's increment (from the rate param or the transport) and the noise stream the random
/// waves draw from.
///
/// The period rule: a period starts in a block when the block begins at phase 0 and that period has not had its draw
/// (`period_open`), or when the phase passes 0 strictly inside the block. A block landing exactly on 2^32 leaves the
/// start to the next block, which begins there, so each period draws once.
struct Lfo {
	dsp::UQ<32> phase{};      ///< Cycles.
	LfoWave wave;             ///< The running wave and its state.
	bool period_open = false; ///< The period starting at `phase` has had its draw.

	/// @brief A note-on: a fresh wave, its phase at the wave's negative extreme (the square's positive one, as ever).
	/// @return The value at the note's start; a sample-and-hold or a walk draws for it, and its first block holds it.
	dsp::Q<31> note_on(types::LFOType shape, dsp::fixed::Cong& noise);

	/// @brief A transport resync: the phase at the wave's zero (sine, triangle) or its negative extreme, moved on by
	/// @p offset cycles; the random waves keep their state unless @p kind resets it.
	void resync(types::LFOType shape, types::LfoResync kind, dsp::UQ<32> offset);

	/// @brief One block of the wave, from the phase where the block starts.
	/// @details Out of line in the classic library: one call a block, and the waves stay ARM code for every caller.
	/// @return The block's value.
	[[nodiscard]] dsp::Q<31> render(const LfoBlock& block, dsp::fixed::Cong& noise);

	/// @brief Rendering skipped: the phase moves on at the configured @p increment (cycles a sample) for every wave.
	[[gnu::always_inline]] constexpr void skip(uint32_t samples, dsp::UQ<32> increment) {
		phase = dsp::advanced(phase, increment, samples);
		period_open = period_open && samples == 0;
	}

private:
	/// One block of @p w: the period rule, the wave's value, the phase moved on.
	template <class Wave>
	dsp::Q<31> run(Wave& w, const LfoBlock& b, dsp::fixed::Cong& noise);
	/// A fresh wave of @p shape, its state zeroed; the period at the phase has had no draw.
	void seat(types::LFOType shape);
	/// Re-seats on a change of shape only, so a random wave's state lasts across blocks.
	void select(types::LFOType shape);
};

} // namespace deluge::instruments::classic::audio::modulation
