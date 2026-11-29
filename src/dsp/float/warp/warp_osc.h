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

#include "dsp/core/pack_f32.h"
#include "dsp/float/osc/band_read.h"
#include "dsp/float/osc/saw_bands.h"
#include "dsp/float/osc/tri_bands.h"
#include "dsp/float/osc/u32_pack.h"
#include "dsp/float/warp/output_warps.h"
#include "dsp/float/warp/phase_warps.h"

#include <algorithm>
#include <array>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <numbers>
#include <optional>
#include <span>
#include <utility>

/// @file
/// @brief fp::warp::Osc: one oscillator with two warp slots, rendered stage-major at 1× or 2×.
/// @details **Passes.** A block is a phasor pass (the increment, FM linear, both syncs: they change the running phasor,
/// so they act first whatever their slot), one pass per read-domain warp in slot order (FM phase, the PW family), a
/// table-read pass, then one pass per output-domain warp in slot order (ring, AM, fold, drive). A slot with feedback
/// (FM phase only) needs each sample's output before the next phase, so it fuses the read-domain warps and the read
/// into one per-sample loop. **Lanes.** One voice per lane: the shape, rate and slot modes are shared, the pitches,
/// depths and ratios are each lane's. **Rate.** At 2× the caller decimates (fp::HalfbandDecimator) after mixing.
/// **Wet.** Every slot renders fully wet; blending against the dry signal is the engine's.
namespace deluge::dsp::fp::warp {

/// @brief The wave a slot-free oscillator reads.
enum class Shape : uint8_t {
	SAW,      ///< The saw bands.
	TRIANGLE, ///< The triangle bands.
	SINE,     ///< The saw set's last band, a sine, rescaled.
	PULSE,    ///< Two saw reads a pulse width apart, subtracted: DC-free, peak to peak 2.
};

/// @brief A warp slot's type and mode.
enum class Mode : uint8_t {
	OFF,         ///< Costs nothing.
	FM_LINEAR,   ///< Phasor: the increment times 1 + signal · depth, through zero.
	FM_PHASE,    ///< Read: signal · depth cycles added to the phase; with feedback, the output's last two samples.
	SYNC_HARD,   ///< Phasor: reset on the master's wrap, or on the signal's rising crossing when there is no master.
	SYNC_RATIO,  ///< Phasor: the read phasor runs at ratio × the pitch and resets on the pitch's wrap.
	RING,        ///< Output: times the signal.
	AM,          ///< Output: times 1 + signal · depth.
	PW_SQUEEZE,  ///< Read: the cycle squeezed into its first width.
	PW_ASYM,     ///< Read: the cycle bent around a moving midpoint.
	PW_HARMONIC, ///< Read: the phase times a ratio from 1 to 9.
	FOLD,        ///< Output: a triangle wavefolder.
	DRIVE,       ///< Output: a cubic soft clip.
};

/// @brief Whether @p m changes the running phasor (it acts in the phasor pass).
[[nodiscard]] constexpr bool is_phasor_warp(Mode m) {
	return m == Mode::FM_LINEAR || m == Mode::SYNC_HARD || m == Mode::SYNC_RATIO;
}
/// @brief Whether @p m rewrites the phase the wave is read at.
[[nodiscard]] constexpr bool is_read_warp(Mode m) {
	return m == Mode::FM_PHASE || m == Mode::PW_SQUEEZE || m == Mode::PW_ASYM || m == Mode::PW_HARMONIC;
}
/// @brief Whether @p m processes the rendered samples.
[[nodiscard]] constexpr bool is_output_warp(Mode m) {
	return m == Mode::RING || m == Mode::AM || m == Mode::FOLD || m == Mode::DRIVE;
}

/// @brief The render rate as a multiple of the output rate.
enum class Rate : uint8_t {
	X1 = 1, ///< No oversampling: the unwarped path, and the fallback under CPU pressure.
	X2 = 2, ///< Twice the output rate; the caller decimates.
};

/// @brief An oscillator's per-lane settings.
struct OscSettings {
	f32 frequency = 0.01f;  ///< f0/fs at the output rate, clamped to [1e−6, 0.45].
	f32 pulse_width = 0.5f; ///< PULSE only: the high share of the cycle, clamped to [0.01, 0.99].
};

/// @brief A slot's per-lane settings.
struct SlotSettings {
	f32 depth = 0.f; ///< 0 to 1; what it scales is the mode's (slot_values).
	f32 ratio = 1.f; ///< SYNC_RATIO only: the read phasor's pitch over the note's, clamped to [1, 16].
};

inline constexpr f32 kFmLinearRange = 4.f;  ///< FM_LINEAR: depth 1 swings the increment ×(1 ± 4).
inline constexpr f32 kFmPhaseRange = 2.f;   ///< FM_PHASE: depth 1 is ±2 cycles (index ≈ 12.6 rad).
inline constexpr f32 kSqueezeRange = 0.9f;  ///< PW_SQUEEZE: depth 1 is a width of 0.1.
inline constexpr f32 kAsymRange = 0.45f;    ///< PW_ASYM: depth 1 puts the midpoint at 0.05.
inline constexpr f32 kHarmonicRange = 8.f;  ///< PW_HARMONIC: depth 1 is a ratio of 9.
inline constexpr f32 kFoldRange = 15.f;     ///< FOLD: depth 1 is a gain of 16.
inline constexpr f32 kDriveRange = 7.f;     ///< DRIVE: depth 1 is a gain of 8.
inline constexpr f32 kSyncRatioMax = 16.f;  ///< SYNC_RATIO's largest ratio.
inline constexpr f32 kMaxIncrement = 0.49f; ///< A ratio phasor's increment stays below half a cycle.

/// @brief One lane's slot coefficients for one block, before they go into their lanes.
struct SlotValues {
	f32 depth = 0.f;        ///< FM: depth; AM: depth; FOLD and DRIVE: gain.
	f32 a = 0.f;            ///< PW_SQUEEZE: width; PW_ASYM: midpoint; PW_HARMONIC: the ratio's fraction.
	f32 b = 0.f;            ///< PW_SQUEEZE: 1/width; PW_ASYM: rise.
	f32 c = 0.f;            ///< PW_ASYM: fall.
	uint32_t k_whole = 1;   ///< PW_HARMONIC: the ratio's whole part.
	uint32_t ratio_inc = 0; ///< SYNC_RATIO: the read phasor's increment at the render rate.
	f32 rate_factor = 1.f;  ///< How much faster than the pitch the warped wave's steepest part runs: the band choice.
};

/// @brief @p mode's coefficients for one lane at @p settings, the oscillator at @p render_frequency (cycles per
/// render-rate sample).
/// @details rate_factor is a heuristic the alias gate checks: FM phase's sidebands depend on the modulator's pitch,
/// which the slot does not know, so it takes 1 + depth.
[[nodiscard]] inline SlotValues slot_values(Mode mode, const SlotSettings& settings, f32 render_frequency) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	const f32 d = std::clamp(settings.depth, 0.f, 1.f);
	SlotValues v;
	switch (mode) {
	case Mode::FM_LINEAR:
		v.depth = kFmLinearRange * d;
		v.rate_factor = 1.f + v.depth;
		break;
	case Mode::FM_PHASE:
		v.depth = kFmPhaseRange * d;
		v.rate_factor = 1.f + v.depth;
		break;
	case Mode::SYNC_RATIO: {
		const f32 ratio = std::clamp(settings.ratio, 1.f, kSyncRatioMax);
		v.ratio_inc = increment_of(std::min(render_frequency * ratio, kMaxIncrement));
		v.rate_factor = ratio;
		break;
	}
	case Mode::PW_SQUEEZE:
		v.a = 1.f - (kSqueezeRange * d);
		v.b = 1.f / v.a;
		v.rate_factor = v.b;
		break;
	case Mode::PW_ASYM:
		v.a = 0.5f - (kAsymRange * d);
		v.b = 0.5f / v.a;
		v.c = 0.5f / (1.f - v.a);
		v.rate_factor = v.b;
		break;
	case Mode::PW_HARMONIC: {
		const f32 k = 1.f + (kHarmonicRange * d);
		v.k_whole = static_cast<uint32_t>(k);
		v.a = k - static_cast<f32>(v.k_whole);
		v.rate_factor = k;
		break;
	}
	case Mode::AM:
		v.depth = d;
		break;
	case Mode::FOLD:
		v.depth = 1.f + (kFoldRange * d);
		break;
	case Mode::DRIVE:
		v.depth = 1.f + (kDriveRange * d);
		break;
	case Mode::OFF:
	case Mode::SYNC_HARD:
	case Mode::RING:
		break;
	}
	return v;
}

/// @brief What a block's slots read, at the render rate.
template <class V>
struct Inputs {
	/// Per slot: the modulator signal (FM, ring, AM; a hard sync's crossing source), or empty for silence.
	std::array<std::span<const V>, 2> signal{};
	/// Per slot: SYNC_HARD's master phase (another oscillator's phasor), or empty to sync on the signal's crossings.
	std::array<std::span<const U32Of<V>>, 2> master{};
};

/// @brief One oscillator with two warp slots. See the file's description.
/// @tparam V f32 for one voice, Pack<f32, N> for one per lane.
template <class V>
class Osc {
public:
	using P = U32Of<V>;                      ///< The phase type.
	static constexpr std::size_t kSlots = 2; ///< Warp slots.

	/// @brief Sets the wave. Configure the lanes after.
	void set_shape(Shape shape) { shape_ = shape; }
	/// @brief Sets the render rate. Configure the lanes after.
	void set_rate(Rate rate) { rate_ = rate; }
	/// @brief Sets slot @p slot's mode; @p feedback (FM_PHASE only, one slot at most) feeds it the output.
	/// Configure the lanes after.
	void set_slot(std::size_t slot, Mode mode, bool feedback = false) {
		assert(slot < kSlots);
		assert(!feedback || mode == Mode::FM_PHASE);
		modes_[slot] = mode;
		if (feedback) {
			feedback_slot_ = slot;
		}
		else if (feedback_slot_ == slot) {
			feedback_slot_.reset();
		}
		assert(modes_[0] != Mode::SYNC_RATIO || modes_[1] != Mode::SYNC_RATIO); // one ratio phasor
	}

	/// @brief Lane @p lane's pitch, pulse width and slot amounts, for the current shape, rate and modes.
	void configure(std::size_t lane, const OscSettings& osc, const std::array<SlotSettings, kSlots>& slots) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		const f32 render_frequency =
		    std::clamp(osc.frequency, 1e-6f, 0.45f) / static_cast<f32>(std::to_underlying(rate_));
		put_lane(c_.inc, lane, increment_of(render_frequency));
		put_lane(c_.pulse_width, lane, increment_of(std::clamp(osc.pulse_width, 0.01f, 0.99f)));
		f32 effective = render_frequency;
		for (std::size_t s = 0; s < kSlots; ++s) {
			const SlotValues v = slot_values(modes_[s], slots[s], render_frequency);
			put_lane(c_.slot[s].depth, lane, v.depth);
			put_lane(c_.slot[s].a, lane, v.a);
			put_lane(c_.slot[s].b, lane, v.b);
			put_lane(c_.slot[s].c, lane, v.c);
			put_lane(c_.slot[s].k_whole, lane, v.k_whole);
			put_lane(c_.slot[s].ratio_inc, lane, v.ratio_inc);
			effective = effective * v.rate_factor;
		}
		// At 2x the band stops at the output's Nyquist, a quarter of the render rate.
		const f32 limit = rate_ == Rate::X2 ? 2.f * effective : effective;
		const std::size_t band = shape_ == Shape::SINE ? kSawBands - 1 : saw_band_for(limit);
		put_lane(c_.band, lane, static_cast<uint32_t>(band * (kSawBandSize + 1)));
	}

	/// @brief Every lane's phasors and feedback at rest.
	void reset() { st_ = State{}; }

	/// @brief Renders @p out (render-rate samples) from @p in, using @p phase_scratch (at least out.size()).
	void render(std::span<V> out, std::span<P> phase_scratch, const Inputs<V>& in) {
		assert(phase_scratch.size() >= out.size());
		const std::span<P> phase = phase_scratch.first(out.size());
		advance(phase, in);
		if (feedback_slot_) {
			read_fused(out, phase, in);
		}
		else {
			for (std::size_t s = 0; s < kSlots; ++s) {
				if (is_read_warp(modes_[s])) {
					for (std::size_t i = 0; i < phase.size(); ++i) {
						phase[i] = warp_read(s, phase[i], signal_at(in, s, i));
					}
				}
			}
			read_all(out, phase);
		}
		for (std::size_t s = 0; s < kSlots; ++s) {
			if (is_output_warp(modes_[s])) {
				for (std::size_t i = 0; i < out.size(); ++i) {
					out[i] = warp_output(s, out[i], signal_at(in, s, i));
				}
			}
		}
	}

private:
	struct SlotCoefficients {
		V depth{0.f};
		V a{0.f};
		V b{0.f};
		V c{0.f};
		P k_whole{uint32_t{1}};
		P ratio_inc{uint32_t{0}};
	};
	struct Coefficients {
		P inc{uint32_t{0}};
		P pulse_width{uint32_t{0}};
		P band{uint32_t{0}};
		std::array<SlotCoefficients, kSlots> slot{};
	};
	struct State {
		P phase{uint32_t{0}};
		P ratio_phase{uint32_t{0}};
		std::array<P, kSlots> master_previous{P{uint32_t{0}}, P{uint32_t{0}}};
		std::array<V, kSlots> signal_previous{V{0.f}, V{0.f}};
		V feedback1{0.f};
		V feedback2{0.f};
	};

	[[nodiscard]] static V signal_at(const Inputs<V>& in, std::size_t s, std::size_t i) {
		return in.signal[s].empty() ? V{0.f} : in.signal[s][i];
	}

	/// The phasor pass: each sample's increment (FM linear), step, resets (syncs), and the phase the wave is read at.
	void advance(std::span<P> phase, const Inputs<V>& in) {
		for (std::size_t i = 0; i < phase.size(); ++i) {
			P inc = c_.inc;
			for (std::size_t s = 0; s < kSlots; ++s) {
				if (modes_[s] == Mode::FM_LINEAR) {
					inc = fm_linear(inc, signal_at(in, s, i), c_.slot[s].depth);
				}
			}
			const P before = st_.phase;
			st_.phase = st_.phase + inc;
			P read = st_.phase;
			for (std::size_t s = 0; s < kSlots; ++s) {
				if (modes_[s] == Mode::SYNC_HARD) {
					if (in.master[s].empty()) {
						const V now = signal_at(in, s, i);
						st_.phase = sync_reset(st_.phase, rising(st_.signal_previous[s], now));
						st_.signal_previous[s] = now;
					}
					else {
						const P now = in.master[s][i];
						st_.phase = sync_reset(st_.phase, wrapped(st_.master_previous[s], now));
						st_.master_previous[s] = now;
					}
					read = st_.phase;
				}
				else if (modes_[s] == Mode::SYNC_RATIO) {
					st_.ratio_phase = sync_reset(st_.ratio_phase + c_.slot[s].ratio_inc, wrapped(before, st_.phase));
					read = st_.ratio_phase;
				}
			}
			phase[i] = read;
		}
	}

	/// Slot @p s's read-domain warp of @p p.
	[[nodiscard]] P warp_read(std::size_t s, P p, V signal) const {
		const SlotCoefficients& k = c_.slot[s];
		switch (modes_[s]) {
		case Mode::FM_PHASE:
			return pm(p, signal, k.depth);
		case Mode::PW_SQUEEZE:
			return pw_squeeze(p, k.a, k.b);
		case Mode::PW_ASYM:
			return pw_asym(p, k.a, k.b, k.c);
		case Mode::PW_HARMONIC:
			return pw_harmonic(p, k.k_whole, k.a);
		default:
			return p;
		}
	}

	/// Slot @p s's output-domain warp of @p x.
	[[nodiscard]] V warp_output(std::size_t s, V x, V signal) const {
		const SlotCoefficients& k = c_.slot[s];
		switch (modes_[s]) {
		case Mode::RING:
			return ring(x, signal);
		case Mode::AM:
			return am(x, signal, k.depth);
		case Mode::FOLD:
			return fold(x, k.depth);
		case Mode::DRIVE:
			return drive(x, k.depth);
		default:
			return x;
		}
	}

	template <Shape S>
	[[nodiscard]] V read_shape(P p) const {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		if constexpr (S == Shape::SAW) {
			return read_band<V>(saw_bands(), c_.band, p);
		}
		else if constexpr (S == Shape::TRIANGLE) {
			return read_band<V>(tri_bands(), c_.band, p);
		}
		else if constexpr (S == Shape::SINE) {
			// The saw set's last band is −(2/π)·sin.
			return read_band<V>(saw_bands(), c_.band, p) * V{-std::numbers::pi_v<f32> / 2.f};
		}
		else {
			return read_band<V>(saw_bands(), c_.band, p) - read_band<V>(saw_bands(), c_.band, p + c_.pulse_width);
		}
	}

	[[nodiscard]] V read(P p) const {
		switch (shape_) {
		case Shape::SAW:
			return read_shape<Shape::SAW>(p);
		case Shape::TRIANGLE:
			return read_shape<Shape::TRIANGLE>(p);
		case Shape::SINE:
			return read_shape<Shape::SINE>(p);
		case Shape::PULSE:
			return read_shape<Shape::PULSE>(p);
		}
		return V{0.f};
	}

	template <Shape S>
	void read_each(std::span<V> out, std::span<const P> phase) const {
		for (std::size_t i = 0; i < out.size(); ++i) {
			out[i] = read_shape<S>(phase[i]);
		}
	}

	/// The read pass, the shape dispatched once.
	void read_all(std::span<V> out, std::span<const P> phase) const {
		switch (shape_) {
		case Shape::SAW:
			read_each<Shape::SAW>(out, phase);
			break;
		case Shape::TRIANGLE:
			read_each<Shape::TRIANGLE>(out, phase);
			break;
		case Shape::SINE:
			read_each<Shape::SINE>(out, phase);
			break;
		case Shape::PULSE:
			read_each<Shape::PULSE>(out, phase);
			break;
		}
	}

	/// The read-domain warps and the read as one per-sample loop, for a feedback slot. Feedback is the mean of the last
	/// two outputs, which keeps it from hunting at high depth.
	void read_fused(std::span<V> out, std::span<const P> phase, const Inputs<V>& in) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		for (std::size_t i = 0; i < out.size(); ++i) {
			P q = phase[i];
			for (std::size_t s = 0; s < kSlots; ++s) {
				if (feedback_slot_ == s) {
					q = pm(q, (st_.feedback1 + st_.feedback2) * V{0.5f}, c_.slot[s].depth);
				}
				else if (is_read_warp(modes_[s])) {
					q = warp_read(s, q, signal_at(in, s, i));
				}
			}
			const V y = read(q);
			st_.feedback2 = st_.feedback1;
			st_.feedback1 = y;
			out[i] = y;
		}
	}

	Shape shape_ = Shape::SAW;
	Rate rate_ = Rate::X1;
	std::array<Mode, kSlots> modes_{Mode::OFF, Mode::OFF};
	std::optional<std::size_t> feedback_slot_;
	Coefficients c_{};
	State st_{};
};

} // namespace deluge::dsp::fp::warp
