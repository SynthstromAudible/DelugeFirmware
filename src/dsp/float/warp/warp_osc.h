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
#include "dsp/core/poly_kernel.h"
#include "dsp/core/sample.h"
#include "dsp/core/supersaw_tuning.h"
#include "dsp/float/filter/allpass_halfband.h"
#include "dsp/float/math/blep.h"
#include "dsp/float/math/param_ramp.h"
#include "dsp/float/math/sine.h"
#include "dsp/float/osc/band_read.h"
#include "dsp/float/osc/saw_bands.h"
#include "dsp/float/osc/tri_bands.h"
#include "dsp/float/osc/u32_pack.h"
#include "dsp/float/warp/output_warps.h"
#include "dsp/float/warp/phase_warps.h"
#include "dsp/float/wavetable/read.h"
#include "dsp/float/wavetable/rotate.h"
#include "dsp/float/wavetable/table.h"

import std.compat;
import deluge.base.contract;

/// @file
/// @brief fp::warp::Osc: one oscillator with two warp slots, rendered stage-major at 1× or 2×.
/// @details **Passes.** A block is a phasor pass (the increment, FM linear, both syncs: they change the running phasor,
/// so they act first whatever their slot), one pass per read-domain warp in slot order (FM phase, the PW family), a
/// table-read pass, then one pass per output-domain warp in slot order (ring, AM, fold, drive). A slot with feedback
/// (FM phase only) needs each sample's output before the next phase, so it fuses the read-domain warps and the read
/// into one per-sample loop. **Lanes.** One voice per lane: the shape, rate and slot modes are shared, the pitches,
/// depths and ratios are each lane's. **Rate.** At 2× the caller decimates (warp::Decimator) after mixing.
/// **Wet.** Each slot's dry/wet blends in its domain (a read warp's phase displacement, an output warp's samples, the
/// phasor warps against a dry phasor's read); a slot at wet 1 in every lane takes the fully wet path unchanged.
/// **SUPER** runs its copies copy-major through the phasor, read-warp and read passes, summing at each copy's gain;
/// the output warps then act on the sum.
namespace deluge::dsp::fp::warp {

/// @brief The wave a slot-free oscillator reads.
enum class Shape : uint8_t {
	SAW,          ///< The saw bands.
	TRIANGLE,     ///< The triangle bands.
	SINE,         ///< The saw set's last band, a sine, rescaled.
	PULSE,        ///< Two saw reads a pulse width apart, subtracted: DC-free, peak to peak 2.
	WAVETABLE,    ///< A user wavetable (OscModes::table) read bilinearly at the phase and the ramped frame position.
	WAVETABLE_2D, ///< A rotating wavetable: each cycle read along the line through (½, position) at the angle, the
	              ///< frame axis mirrored, the wrap's step corrected by a polyBLEP; one sample late.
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
	SUPER, ///< Phasor: up to kSuperCopies detuned copies of the phasor, each read and summed (one per oscillator).
	SCAN, ///< Wavetable frame position: signal · depth · ½ added to the position each sample (a no-op on other shapes).
};

/// @brief Whether @p m changes the running phasor (it acts in the phasor pass).
[[nodiscard]] constexpr bool is_phasor_warp(Mode m) {
	return m == Mode::FM_LINEAR || m == Mode::SYNC_HARD || m == Mode::SYNC_RATIO || m == Mode::SUPER;
}
/// @brief Whether @p m rewrites the phase the wave is read at.
[[nodiscard]] constexpr bool is_read_warp(Mode m) {
	return m == Mode::FM_PHASE || m == Mode::PW_SQUEEZE || m == Mode::PW_ASYM || m == Mode::PW_HARMONIC;
}
/// @brief Whether @p m moves a wavetable's frame position (none of the other domains: it acts in the read loops, after
/// the read warps whatever its slot).
[[nodiscard]] constexpr bool is_scan_warp(Mode m) {
	return m == Mode::SCAN;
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

/// @brief The coefficients of the half-band a 2× render is decimated through: −70 dB from 0.3 of the render rate,
/// which leaves the alias gate's 2× shares within a dB of a 47-tap FIR's at a quarter of its cost or less
/// (`docs/dev/a9_dsp_performance.md`, "Fewer operations").
inline constexpr std::size_t kDecimatorCoefs = 4;
/// @brief A 2× render's decimator over V, with its own state.
template <class V>
using Decimator = AllpassHalfbandDecimator<V, kDecimatorCoefs>;
/// @brief A 2× render's decimator's carried state over V, for a caller that holds it apart.
template <class V>
using DecimatorStateT = AllpassHalfbandStateT<V, kDecimatorCoefs>;

/// @brief @p in, rendered at 2×, decimated into @p out through @p state.
/// @pre `in.size() == 2 * out.size()`.
template <class V>
void decimate(DecimatorStateT<V>& state, std::span<const V> in, std::span<V> out) {
	allpass_halfband_decimate(state, in, out);
}

/// @brief An oscillator's settings in each lane of V.
template <class V>
struct OscSettingsT {
	V frequency{0.01f};  ///< f0/fs at the output rate, clamped to [1e−6, 0.45] (NaN reads 1e−6).
	V pulse_width{0.5f}; ///< PULSE only: the high share of the cycle, clamped to [0.01, 0.99] (NaN reads 0.5).
	V position{0.f};     ///< WAVETABLE(_2D): the frame position, clamped to [0, 1] (NaN reads 0); ramped per sample.
	V angle{0.f};        ///< WAVETABLE_2D: the read's angle in degrees, clamped to [−90, 90] (NaN reads 0).
};
using OscSettings = OscSettingsT<f32>;

/// @brief A slot's settings in each lane of V.
template <class V>
struct SlotSettingsT {
	V depth{0.f}; ///< 0 to 1 (NaN reads 0); what it scales is the mode's (slot_values).
	V ratio{1.f}; ///< SYNC_RATIO only: the read phasor's pitch over the note's, clamped to [1, 16] (NaN reads 1).
	V wet{1.f};   ///< 0 to 1: how much of the warp is heard, as the slot's domain blends it.
};
using SlotSettings = SlotSettingsT<f32>;

inline constexpr f32 kFmLinearRange = 4.f;     ///< FM_LINEAR: depth 1 swings the increment ×(1 ± 4).
inline constexpr f32 kFmPhaseRange = 2.f;      ///< FM_PHASE: depth 1 is ±2 cycles (index ≈ 12.6 rad).
inline constexpr f32 kSqueezeRange = 0.9f;     ///< PW_SQUEEZE: depth 1 is a width of 0.1.
inline constexpr f32 kAsymRange = 0.45f;       ///< PW_ASYM: depth 1 puts the midpoint at 0.05.
inline constexpr f32 kHarmonicRange = 8.f;     ///< PW_HARMONIC: depth 1 is a ratio of 9.
inline constexpr f32 kFoldRange = 15.f;        ///< FOLD: depth 1 is a gain of 16.
inline constexpr f32 kDriveRange = 7.f;        ///< DRIVE: depth 1 is a gain of 8.
inline constexpr f32 kSyncRatioMax = 16.f;     ///< SYNC_RATIO's largest ratio.
inline constexpr f32 kMaxIncrement = 0.49f;    ///< A ratio phasor's increment stays below half a cycle.
inline constexpr std::size_t kSuperCopies = 7; ///< SUPER's most copies: the centre and three pairs.

/// @brief SUPER's values in each lane of V.
template <class V>
struct SuperValuesT {
	V detune{0.f};      ///< Each side copy's increment is `inc · (1 + offset · detune)`.
	V centre{1.f};      ///< The centre copy's gain.
	V side{0.f};        ///< Each side copy's gain.
	V rate_factor{1.f}; ///< The widest heard copy's increment over the centre's.
};
using SuperValues = SuperValuesT<f32>;

/// @brief SUPER's values for @p count copies at @p settings (depth: spread; wet: toward the centre alone).
/// @details As the fixed Supersaw: detune is the spread squared, the gains Szabo's centre and side mix normalised to
/// one copy's power. Wet then moves the gains from the centre alone at 1 (wet 0) to that mix (wet 1). One copy, or
/// wet 0, is the plain oscillator: gain 1, rate factor 1.
template <class V>
[[nodiscard]] inline SuperValuesT<V> super_values(std::size_t count, const SlotSettingsT<V>& settings) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	const std::size_t n = std::clamp<std::size_t>(count, 1, kSuperCopies);
	const V spread = V{supersaw::kMaxSpread} * clamp_lanes(or_if_nan(settings.depth, 0.f), 0.f, 1.f);
	const V wet = clamp_lanes(settings.wet, 0.f, 1.f);
	SuperValuesT<V> v;
	v.detune = spread * spread;
	if (n == 1) {
		return v;
	}
	const V centre = supersaw::centre_mix(spread);
	const V side = supersaw::side_mix(spread);
	const V norm = rsqrt((centre * centre) + (V{static_cast<f32>(n - 1)} * (side * side)));
	v.centre = V{1.f} + (((centre * norm) - V{1.f}) * wet);
	v.side = (side * norm) * wet;
	f32 widest = 0.f;
	for (std::size_t k = 1; k < n; ++k) {
		widest = std::max(widest, std::abs(supersaw::kDetuneOffsets[k]));
	}
	v.rate_factor = select(wet > V{0.f}, V{1.f} + (V{widest} * v.detune), V{1.f});
	return v;
}
/// @brief One lane's SUPER values.
[[nodiscard]] inline SuperValues super_values(std::size_t count, const SlotSettings& settings) {
	return super_values<f32>(count, settings);
}

/// @brief A slot's coefficients for one block, in each lane of V.
template <class V>
struct SlotValuesT {
	V depth{0.f};                    ///< FM: depth; AM: depth; FOLD and DRIVE: gain.
	V a{0.f};                        ///< PW_SQUEEZE: width; PW_ASYM: midpoint; PW_HARMONIC: the ratio's fraction.
	V b{0.f};                        ///< PW_SQUEEZE: 1/width; PW_ASYM: rise.
	V c{0.f};                        ///< PW_ASYM: fall.
	U32Of<V> k_whole{uint32_t{1}};   ///< PW_HARMONIC: the ratio's whole part.
	U32Of<V> ratio_inc{uint32_t{0}}; ///< SYNC_RATIO: the read phasor's increment at the render rate.
	V rate_factor{1.f};              ///< How much faster than the pitch the warped wave's steepest part runs.
};
using SlotValues = SlotValuesT<f32>;

/// @brief @p mode's coefficients in each lane at @p settings, the oscillator at @p render_frequency (cycles per
/// render-rate sample); the divisions by dsp::reciprocal, within 2 ulps of the quotient.
/// @details rate_factor is a heuristic the alias gate checks: FM phase's sidebands depend on the modulator's pitch,
/// which the slot does not know, so it takes 1 + depth.
template <class V>
[[nodiscard]] inline SlotValuesT<V> slot_values(Mode mode, const SlotSettingsT<V>& settings, V render_frequency) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	const V d = clamp_lanes(or_if_nan(settings.depth, 0.f), 0.f, 1.f); // NaN reads 0
	SlotValuesT<V> v;
	switch (mode) {
	case Mode::FM_LINEAR:
		v.depth = V{kFmLinearRange} * d;
		v.rate_factor = V{1.f} + v.depth;
		break;
	case Mode::FM_PHASE:
		v.depth = V{kFmPhaseRange} * d;
		v.rate_factor = V{1.f} + v.depth;
		break;
	case Mode::SYNC_RATIO: {
		const V ratio = clamp_lanes(or_if_nan(settings.ratio, 1.f), 1.f, kSyncRatioMax); // NaN reads 1
		v.ratio_inc = increment_of(min(render_frequency * ratio, V{kMaxIncrement}));
		v.rate_factor = ratio;
		break;
	}
	case Mode::PW_SQUEEZE:
		v.a = V{1.f} - (V{kSqueezeRange} * d);
		v.b = reciprocal(v.a);
		v.rate_factor = v.b;
		break;
	case Mode::PW_ASYM:
		v.a = V{0.5f} - (V{kAsymRange} * d);
		v.b = V{0.5f} * reciprocal(v.a);
		v.c = V{0.5f} * reciprocal(V{1.f} - v.a);
		v.rate_factor = v.b;
		break;
	case Mode::PW_HARMONIC: {
		const V k = V{1.f} + (V{kHarmonicRange} * d);
		v.k_whole = truncate_to_u32(k);
		v.a = k - trunc_nonnegative(k);
		v.rate_factor = k;
		break;
	}
	case Mode::AM:
		v.depth = d;
		break;
	case Mode::FOLD:
		v.depth = V{1.f} + (V{kFoldRange} * d);
		break;
	case Mode::DRIVE:
		v.depth = V{1.f} + (V{kDriveRange} * d);
		break;
	case Mode::SCAN:
		v.depth = d;
		v.rate_factor = V{1.f} + v.depth; // a heuristic, as FM phase's: the alias gate checks it
		break;
	// No stacked labels: each mode that shares a body says so with [[fallthrough]], so a case inserted among them shows
	// what it captures (stacked labels are grouping, which -Wimplicit-fallthrough cannot see).
	case Mode::OFF:
		[[fallthrough]];
	case Mode::SYNC_HARD:
		[[fallthrough]];
	case Mode::RING:
		[[fallthrough]];
	case Mode::SUPER: // its values are super_values'
		break;
	}
	return v;
}
/// @brief One lane's slot values.
[[nodiscard]] inline SlotValues slot_values(Mode mode, const SlotSettings& settings, f32 render_frequency) {
	return slot_values<f32>(mode, settings, render_frequency);
}

/// @brief What a block's slots read, at the render rate.
template <class V>
struct Inputs {
	/// Per slot: the modulator signal (FM, ring, AM; a hard sync's crossing source), or empty for silence.
	std::array<std::span<const V>, 2> signal{};
	/// Per slot: SYNC_HARD's master phase (another oscillator's phasor), or empty to sync on the signal's crossings.
	std::array<std::span<const U32Of<V>>, 2> master{};
};

/// @brief An oscillator's sound-level choices, which every lane shares.
struct OscModes {
	Shape shape = Shape::SAW;                       ///< The wave.
	Rate rate = Rate::X1;                           ///< The render rate.
	std::array<Mode, 2> slot{Mode::OFF, Mode::OFF}; ///< Each slot's mode.
	int8_t feedback_slot = -1;                      ///< The FM_PHASE slot fed its own output, or −1.
	uint8_t super_count = kSuperCopies;             ///< SUPER: the copies read, 1 to kSuperCopies.
	const wavetable::View* table = nullptr;         ///< WAVETABLE: the table every lane reads; none renders silence.
	friend constexpr bool operator==(const OscModes&, const OscModes&) = default;
};

/// @brief The slot that is SUPER under @p m, or −1.
[[nodiscard]] constexpr int super_slot(const OscModes& m) {
	for (std::size_t s = 0; s < m.slot.size(); ++s) {
		if (m.slot[s] == Mode::SUPER) {
			return static_cast<int>(s);
		}
	}
	return -1;
}

/// @brief Whether @p m keeps the oscillator's rules: one SYNC_RATIO at most (one ratio phasor), one SUPER at most, no
/// SUPER with SYNC_RATIO (a ratio phasor per copy is not built), no SUPER on a wavetable beside a feedback slot (the
/// fused SUPER loop has no wavetable read), and a copy count from 1 to kSuperCopies.
[[nodiscard]] constexpr bool modes_allowed(const OscModes& m) {
	const bool one_ratio = m.slot[0] != Mode::SYNC_RATIO || m.slot[1] != Mode::SYNC_RATIO;
	const bool one_super = m.slot[0] != Mode::SUPER || m.slot[1] != Mode::SUPER;
	const bool no_ratio = m.slot[0] != Mode::SYNC_RATIO && m.slot[1] != Mode::SYNC_RATIO;
	const bool super_alone = super_slot(m) < 0 || no_ratio; // no SUPER beside a ratio phasor
	const bool count = m.super_count >= 1 && m.super_count <= kSuperCopies;
	// SUPER on a wavetable: copy-major, not beside a feedback slot (the fused SUPER loop has no wavetable read).
	const bool super_table =
	    super_slot(m) < 0 || m.feedback_slot < 0 || (m.shape != Shape::WAVETABLE && m.shape != Shape::WAVETABLE_2D);
	return one_ratio && one_super && super_alone && count && super_table;
}

/// @brief SUPER's side phasors at rest: golden-ratio steps from a centre at 0, in every lane.
template <class V>
[[nodiscard]] std::array<U32Of<V>, kSuperCopies - 1> side_phases() {
	std::array<U32Of<V>, kSuperCopies - 1> a{};
	for (std::size_t i = 0; i < a.size(); ++i) {
		a[i] = U32Of<V>{supersaw::side_phase(0, i)};
	}
	return a;
}

/// @brief One slot's block values over V.
template <class V>
struct SlotBlockT {
	V depth{0.f};                    ///< As SlotValues::depth.
	V a{0.f};                        ///< As SlotValues::a.
	V b{0.f};                        ///< As SlotValues::b.
	V c{0.f};                        ///< As SlotValues::c.
	U32Of<V> k_whole{uint32_t{1}};   ///< As SlotValues::k_whole.
	U32Of<V> ratio_inc{uint32_t{0}}; ///< As SlotValues::ratio_inc.
	V wet{1.f};                      ///< The slot's dry/wet.
	// NOLINTNEXTLINE(readability-identifier-naming): `fields` is the name set_lane requires.
	static constexpr auto fields =
	    std::tuple{&SlotBlockT::depth,   &SlotBlockT::a,         &SlotBlockT::b,  &SlotBlockT::c,
		           &SlotBlockT::k_whole, &SlotBlockT::ratio_inc, &SlotBlockT::wet};
};

/// @brief An oscillator's block values over V: its increment, pulse width, table band and slots.
template <class V>
struct OscBlockT {
	U32Of<V> inc{uint32_t{0}};           ///< At the render rate.
	U32Of<V> pulse_width{uint32_t{0}};   ///< PULSE: the second read's offset.
	U32Of<V> band{uint32_t{0}};          ///< The table band's offset (WAVETABLE: in bytes into the table).
	U32Of<V> band_bits{uint32_t{11}};    ///< log2 of the band's size.
	V position{0.f};                     ///< WAVETABLE: the block's target frame position.
	V wt_row_bytes{0.f};                 ///< WAVETABLE: the band's row in bytes, as f32.
	V wt_gain{0.f};                      ///< WAVETABLE: the band's gain.
	V rot_cos_minus_1{0.f};              ///< WAVETABLE_2D: cos θ − 1 (exactly 0 at θ = 0).
	V rot_sin{0.f};                      ///< WAVETABLE_2D: sin θ.
	std::array<SlotBlockT<V>, 2> slot{}; ///< Each slot's values.
	V super_detune{0.f};                 ///< SUPER: as SuperValues::detune.
	V super_centre{1.f};                 ///< SUPER: the centre copy's gain.
	V super_side{0.f};                   ///< SUPER: each side copy's gain.
	// NOLINTNEXTLINE(readability-identifier-naming): `fields` is the name set_lane requires.
	static constexpr auto fields = std::tuple{
	    &OscBlockT::inc,       &OscBlockT::pulse_width,  &OscBlockT::band,         &OscBlockT::band_bits,
	    &OscBlockT::position,  &OscBlockT::wt_row_bytes, &OscBlockT::wt_gain,      &OscBlockT::rot_cos_minus_1,
	    &OscBlockT::rot_sin,   &OscBlockT::slot,         &OscBlockT::super_detune, &OscBlockT::super_centre,
	    &OscBlockT::super_side};
};

/// @brief An oscillator's carried state over V. OscStateT{} is at rest.
template <class V>
struct OscStateT {
	U32Of<V> phase{uint32_t{0}};       ///< The phasor.
	U32Of<V> ratio_phase{uint32_t{0}}; ///< SYNC_RATIO's read phasor.
	std::array<U32Of<V>, 2> master_previous{U32Of<V>{uint32_t{0}}, U32Of<V>{uint32_t{0}}}; ///< Each slot's last master.
	std::array<V, 2> signal_previous{V{0.f}, V{0.f}}; ///< Each slot's last signal, for a crossing.
	V feedback1{0.f};                                 ///< The last output.
	V feedback2{0.f};                                 ///< The one before.
	U32Of<V> dry_phase{uint32_t{0}};                  ///< The plain phasor, for a phasor warp's dry/wet.
	std::array<U32Of<V>, kSuperCopies - 1> super_phase = side_phases<V>();     ///< SUPER: the side copies' phasors.
	std::array<U32Of<V>, kSuperCopies - 1> super_dry_phase = side_phases<V>(); ///< SUPER: their dry phasors.
	V position{-1.f};     ///< WAVETABLE: the frame position; negative at rest (the next block starts at its target).
	V position_step{0.f}; ///< WAVETABLE: the block's per-sample step, for a call inside the block (RampWindow).
	std::array<U32Of<V>, kSuperCopies - 1> super_rot_prev =
	    side_phases<V>(); ///< WAVETABLE_2D + SUPER: each side copy's last read.
	std::array<U32Of<V>, kSuperCopies - 1> super_rot_prev_dry =
	    side_phases<V>();               ///< WAVETABLE_2D + SUPER: each side copy's last dry.
	U32Of<V> rot_prev{uint32_t{0}};     ///< WAVETABLE_2D: the last read phase, for a wrap on a call's first sample.
	U32Of<V> rot_prev_dry{uint32_t{0}}; ///< WAVETABLE_2D: the last dry read phase.
	V rot_held{0.f};                    ///< WAVETABLE_2D: the last sample, emitted at the start of the next call.
	// NOLINTNEXTLINE(readability-identifier-naming): `fields` is the name set_lane requires.
	static constexpr auto fields = std::tuple{&OscStateT::phase,           &OscStateT::ratio_phase,
	                                          &OscStateT::master_previous, &OscStateT::signal_previous,
	                                          &OscStateT::feedback1,       &OscStateT::feedback2,
	                                          &OscStateT::dry_phase,       &OscStateT::super_phase,
	                                          &OscStateT::super_dry_phase, &OscStateT::position,
	                                          &OscStateT::rot_prev,        &OscStateT::rot_prev_dry,
	                                          &OscStateT::rot_held,        &OscStateT::position_step,
	                                          &OscStateT::super_rot_prev,  &OscStateT::super_rot_prev_dry};
};

/// @brief SUPER copy @p k's increment under @p c: the centre's exactly; each side copy's `inc · (1 + offset · detune)`,
/// worked out as linear FM works out its increment, so every lane takes the scalar's arithmetic.
template <class V>
[[nodiscard]] U32Of<V> super_increment(const OscBlockT<V>& c, std::size_t k) {
	return k == 0 ? c.inc : fm_linear(c.inc, V{supersaw::kDetuneOffsets[k]}, c.super_detune);
}

/// @brief SUPER copy @p k's gain under @p c.
template <class V>
[[nodiscard]] V super_gain(const OscBlockT<V>& c, std::size_t k) {
	return k == 0 ? c.super_centre : c.super_side;
}

/// @brief The band of each lane of @p b for its @p limit (the fastest the wave runs): a table search lane by lane,
/// then the band's offset and size and, on a wavetable, its row and gain.
template <class V>
void set_bands(const OscModes& modes, V limit, OscBlockT<V>& b) {
	const bool table =
	    (modes.shape == Shape::WAVETABLE || modes.shape == Shape::WAVETABLE_2D) && modes.table != nullptr;
	for (std::size_t l = 0; l < kLanesOf<V>; ++l) {
		const std::size_t band = modes.shape == Shape::SINE ? kSawBands - 1 : saw_band_for(lane_of(limit, l));
		put_lane(
		    b.band, l,
		    static_cast<uint32_t>(table ? 2 * wavetable::band_offset(modes.table->frames, band) : band_offset(band)));
		put_lane(b.band_bits, l, band_bits(band));
		if (table) {
			put_lane(b.wt_row_bytes, l, static_cast<f32>(2 * wavetable::row_samples(band)));
			put_lane(b.wt_gain, l, modes.table->gain[band]);
		}
	}
}

/// @brief The block values of each lane of V for @p osc and @p slots under @p modes (every lane's): the float values
/// and the increments over V, the band (a table search) and the table's fields lane by lane; a lane takes the scalar's
/// bits. The increments are exact (cycles · 2^32, truncated); the slots' divisions (dsp::reciprocal) and SUPER's norm
/// (dsp::rsqrt) within 2 ulps; WAVETABLE_2D's angle becomes a turn's fraction by a multiply, its rotation within 8
/// ulps.
template <class V>
[[nodiscard]] inline OscBlockT<V> osc_block(const OscModes& modes, const OscSettingsT<V>& osc,
                                            const std::array<SlotSettingsT<V>, 2>& slots) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	OscBlockT<V> b;
	static_assert(std::to_underlying(Rate::X1) == 1 && std::to_underlying(Rate::X2) == 2); // a power of two: exact
	const V render_frequency = clamp_lanes(or_if_nan(osc.frequency, 1e-6f), 1e-6f, 0.45f)
	                           * V{1.f / static_cast<f32>(std::to_underlying(modes.rate))};
	b.inc = increment_of(render_frequency);
	b.pulse_width = increment_of(clamp_lanes(or_if_nan(osc.pulse_width, 0.5f), 0.01f, 0.99f));
	V effective = render_frequency;
	for (std::size_t s = 0; s < 2; ++s) {
		const SlotValuesT<V> v = slot_values<V>(modes.slot[s], slots[s], render_frequency);
		b.slot[s].depth = v.depth;
		b.slot[s].a = v.a;
		b.slot[s].b = v.b;
		b.slot[s].c = v.c;
		b.slot[s].k_whole = v.k_whole;
		b.slot[s].ratio_inc = v.ratio_inc;
		b.slot[s].wet = clamp_lanes(slots[s].wet, 0.f, 1.f);
		if (is_scan_warp(modes.slot[s])) {
			// SCAN moves a wavetable's frame position by signal · a; on any other shape it does nothing at all.
			const bool table_shape = modes.shape == Shape::WAVETABLE || modes.shape == Shape::WAVETABLE_2D;
			b.slot[s].a = table_shape ? (v.depth * V{0.5f}) * b.slot[s].wet : V{0.f};
			effective = table_shape ? effective * v.rate_factor : effective;
			continue;
		}
		effective = effective * v.rate_factor;
	}
	if (const int s = super_slot(modes); s >= 0) {
		const SuperValuesT<V> v = super_values<V>(modes.super_count, slots[static_cast<std::size_t>(s)]);
		b.super_detune = v.detune;
		b.super_centre = v.centre;
		b.super_side = v.side;
		effective = effective * v.rate_factor;
	}
	V turn{0.f}; // WAVETABLE_2D: the angle as a fraction of a turn
	if (modes.shape == Shape::WAVETABLE_2D) {
		turn = clamp_lanes(or_if_nan(osc.angle, 0.f), -90.f, 90.f) * V{1.f / 360.f};
		// A rotated read crosses |cos θ| + |sin θ| times as much table per cycle (at most √2).
		effective = effective * (abs(sine_unit(turn + V{0.25f})) + abs(sine_unit(turn)));
	}
	// At 2x the band stops at the output's Nyquist, a quarter of the render rate.
	const V limit = modes.rate == Rate::X2 ? V{2.f} * effective : effective;
	set_bands(modes, limit, b);
	if (modes.shape == Shape::WAVETABLE_2D) {
		const V half = sine_unit(turn * V{0.5f});
		b.rot_cos_minus_1 = V{-2.f} * (half * half);
		b.rot_sin = sine_unit(turn);
	}
	if (modes.shape == Shape::WAVETABLE || modes.shape == Shape::WAVETABLE_2D) {
		b.position = clamp_lanes(or_if_nan(osc.position, 0.f), 0.f, 1.f);
	}
	return b;
}
/// @brief One lane's block values (a braced OscSettings needs no lane type).
[[nodiscard]] inline OscBlockT<f32> osc_block(const OscModes& modes, const OscSettings& osc,
                                              const std::array<SlotSettings, 2>& slots) {
	return osc_block<f32>(modes, osc, slots);
}

/// @brief Where a call sits in the block its block values are for, in render-rate samples: a pool renders a block in
/// chunks, and the frame position ramps over the block, not over each chunk. A length of 0 makes the call the block.
struct RampWindow {
	std::size_t offset = 0; ///< The call's first sample within the block.
	std::size_t length = 0; ///< The block's length; 0 is the call's.
};

/// @brief WAVETABLE's frame position over a block: the first sample's value, then its per-sample step (param_ramp.h).
template <class V>
struct PositionRamp {
	V value{0.f}; ///< The next sample's position.
	V step{0.f};  ///< Per sample.
};

namespace detail {
template <class V>
struct SuperLanes;

/// The oscillator's passes over V, on its modes, block values and state.
template <class V>
struct OscRender {
	using P = U32Of<V>;
	static constexpr std::size_t kSlots = 2;
	using M = OscModes;
	using C = OscBlockT<V>;
	using S = OscStateT<V>;

	[[nodiscard]] static V signal_at(const Inputs<V>& in, std::size_t s, std::size_t i) {
		return in.signal[s].empty() ? V{0.f} : in.signal[s][i];
	}

	/// The phasor pass: each sample's increment (FM linear), step, resets (syncs), and the phase the wave is read at.
	static void advance(const M& m, const C& c, S& st, std::span<P> phase, const Inputs<V>& in,
	                    std::span<P> dry_phase) {
		const bool phasor_warp = is_phasor_warp(m.slot[0]) || is_phasor_warp(m.slot[1]);
		for (std::size_t i = 0; i < phase.size(); ++i) {
			if (phasor_warp) {
				st.dry_phase = st.dry_phase + c.inc;
				if (!dry_phase.empty()) {
					dry_phase[i] = st.dry_phase;
				}
			}
			P inc = c.inc;
			for (std::size_t s = 0; s < kSlots; ++s) {
				if (m.slot[s] == Mode::FM_LINEAR) {
					inc = fm_linear(inc, signal_at(in, s, i), c.slot[s].depth);
				}
			}
			const P before = st.phase;
			st.phase = st.phase + inc;
			P read = st.phase;
			for (std::size_t s = 0; s < kSlots; ++s) {
				if (m.slot[s] == Mode::SYNC_HARD) {
					if (in.master[s].empty()) {
						const V now = signal_at(in, s, i);
						st.phase = sync_reset(st.phase, rising(st.signal_previous[s], now));
						st.signal_previous[s] = now;
					}
					else {
						const P now = in.master[s][i];
						st.phase = sync_reset(st.phase, wrapped(st.master_previous[s], now));
						st.master_previous[s] = now;
					}
					read = st.phase;
				}
				else if (m.slot[s] == Mode::SYNC_RATIO) {
					st.ratio_phase = sync_reset(st.ratio_phase + c.slot[s].ratio_inc, wrapped(before, st.phase));
					read = st.ratio_phase;
				}
			}
			phase[i] = read;
		}
	}

	/// Slot @p s's read-domain warp of @p p.
	[[nodiscard]] static P warp_read(const M& m, const C& c, std::size_t s, P p, V signal) {
		const SlotBlockT<V>& k = c.slot[s];
		switch (m.slot[s]) {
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
	[[nodiscard]] static V warp_output(const M& m, const C& c, std::size_t s, V x, V signal) {
		const SlotBlockT<V>& k = c.slot[s];
		switch (m.slot[s]) {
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

	template <Shape Sh>
	[[nodiscard]] static V read_shape(const C& c, P p) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		if constexpr (Sh == Shape::SAW) {
			return read_band<V>(saw_bands(), c.band, c.band_bits, p);
		}
		else if constexpr (Sh == Shape::TRIANGLE) {
			return read_band<V>(tri_bands(), c.band, c.band_bits, p);
		}
		else if constexpr (Sh == Shape::SINE) {
			// The saw set's last band is −(2/π)·sin.
			return read_band<V>(saw_bands(), c.band, c.band_bits, p) * V{-std::numbers::pi_v<f32> / 2.f};
		}
		else {
			return read_band<V>(saw_bands(), c.band, c.band_bits, p)
			       - read_band<V>(saw_bands(), c.band, c.band_bits, p + c.pulse_width);
		}
	}

	/// Whether a slot is SCAN.
	[[nodiscard]] static bool has_scan(const M& m) { return is_scan_warp(m.slot[0]) || is_scan_warp(m.slot[1]); }

	/// SCAN's frame offset at sample @p i: each SCAN slot's signal times its depth · ½ · wet (block `a`).
	[[nodiscard]] [[gnu::always_inline]] static V scan_offset(const M& m, const C& c, const Inputs<V>& in,
	                                                          std::size_t i) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		V offset{0.f};
		for (std::size_t s = 0; s < kSlots; ++s) {
			if (is_scan_warp(m.slot[s])) {
				offset = offset + (signal_at(in, s, i) * c.slot[s].a);
			}
		}
		return offset;
	}

	/// The flat read's frame position under SCAN: @p position plus @p offset, clamped to [0, 1].
	[[nodiscard]] [[gnu::always_inline]] static V clamp_unit(V y) {
		if constexpr (std::same_as<V, f32>) {
			return std::clamp(y, 0.f, 1.f);
		}
		else {
			return min(max(y, V{0.f}), V{1.f});
		}
	}

	/// The 2D read's frame position under SCAN, held to [−½, 1.5]: with |u · sin θ| ≤ ½ the mirror's input then stays
	/// in [−1, 2], where it reflects into the table, whatever the offset (two SCAN slots, or a signal past ±1, exceed
	/// the one slot's ½). The identity for every position a single slot under a unit signal reaches.
	[[nodiscard]] [[gnu::always_inline]] static V scan_bound(V y) {
		if constexpr (std::same_as<V, f32>) {
			return std::clamp(y, -0.5f, 1.5f);
		}
		else {
			return min(max(y, V{-0.5f}), V{1.5f});
		}
	}

	/// The wavetable read at phase @p p and frame position @p y.
	[[nodiscard]] [[gnu::always_inline]] static V read_wavetable(const M& m, const C& c, P p, V y) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		const wavetable::View& t = *m.table;
		return wavetable::read_flat<V>(reinterpret_cast<const std::byte*>(t.samples), c.band, c.band_bits,
		                               c.wt_row_bytes, wavetable::stored_frames(t.frames), p, y)
		       * c.wt_gain;
	}

	/// WAVETABLE's read with its table and band loaded once: a loop holds these in registers, where through `m` and
	/// `c` the compiler reloaded them every sample (the output's stores may alias the block).
	struct WavetableReader {
		const std::byte* base; ///< The table's first byte.
		P band;                ///< The band's byte offset.
		P bits;                ///< log2 of the band's size.
		V row_bytes;           ///< The band's row in bytes, as f32.
		uint32_t stored;       ///< The table's stored frames.
		V gain;                ///< The band's gain.
		/// The read at phase @p x and frame position @p y.
		[[nodiscard]] [[gnu::always_inline]] V operator()(P x, V y) const {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
			return wavetable::read_flat<V>(base, band, bits, row_bytes, stored, x, y) * gain;
		}
		/// The read at phase @p x of a frame resolved once (frame_at), for a block whose position holds.
		[[nodiscard]] [[gnu::always_inline]] V at_frame(P x, const wavetable::Frame<V>& frame, P row) const {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
			return wavetable::read_cell<V>(base, band, bits, row, frame, x) * gain;
		}
	};

	/// The reader for @p m's table and @p c's band.
	[[nodiscard]] [[gnu::always_inline]] static WavetableReader wavetable_reader(const M& m, const C& c) {
		return {.base = reinterpret_cast<const std::byte*>(m.table->samples),
		        .band = c.band,
		        .bits = c.band_bits,
		        .row_bytes = c.wt_row_bytes,
		        .stored = wavetable::stored_frames(m.table->frames),
		        .gain = c.wt_gain};
	}

	/// The read at @p p; @p y is WAVETABLE's frame position, which the other shapes ignore.
	[[nodiscard]] static V read(const M& m, const C& c, P p, V y = V{0.f}) {
		switch (m.shape) {
		case Shape::SAW:
			return read_shape<Shape::SAW>(c, p);
		case Shape::TRIANGLE:
			return read_shape<Shape::TRIANGLE>(c, p);
		case Shape::SINE:
			return read_shape<Shape::SINE>(c, p);
		case Shape::PULSE:
			return read_shape<Shape::PULSE>(c, p);
		case Shape::WAVETABLE:
			return read_wavetable(m, c, p, y);
		case Shape::WAVETABLE_2D: // the rotated read goes through render_rotated, never here
			deluge::contract::audit(false);
			return V{0.f};
		}
		return V{0.f};
	}

	template <Shape Sh>
	static void read_each(const C& c, std::span<V> out, std::span<const P> phase) {
		for (std::size_t i = 0; i < out.size(); ++i) {
			out[i] = read_shape<Sh>(c, phase[i]);
		}
	}

	/// The read pass, the shape dispatched once; WAVETABLE ramps its position from @p ramp.
	static void read_all(const M& m, const C& c, std::span<V> out, std::span<const P> phase, PositionRamp<V> ramp,
	                     const Inputs<V>& in) {
		switch (m.shape) {
		case Shape::SAW:
			read_each<Shape::SAW>(c, out, phase);
			break;
		case Shape::TRIANGLE:
			read_each<Shape::TRIANGLE>(c, out, phase);
			break;
		case Shape::SINE:
			read_each<Shape::SINE>(c, out, phase);
			break;
		case Shape::PULSE:
			read_each<Shape::PULSE>(c, out, phase);
			break;
		case Shape::WAVETABLE_2D: // the rotated read goes through render_rotated, never here
			deluge::contract::audit(false);
			std::ranges::fill(out, V{0.f});
			break;
		case Shape::WAVETABLE: {
			const WavetableReader r = wavetable_reader(m, c);
			if (has_scan(m)) {
				for (std::size_t i = 0; i < out.size(); ++i) {
					const V position = ramp_next(ramp.value, ramp.step) + scan_offset(m, c, in, i);
					out[i] = r(phase[i], clamp_unit(position));
				}
				break;
			}
			if (!any(ramp.step < V{0.f}) && !any(ramp.step > V{0.f})) {
				// The position holds in every lane: its frame and fraction are the block's, resolved once.
				const wavetable::Frame<V> frame = wavetable::frame_at<V>(r.row_bytes, r.stored, ramp.value);
				const P row = wavetable::detail::to_u32(r.row_bytes);
				for (std::size_t i = 0; i < out.size(); ++i) {
					out[i] = r.at_frame(phase[i], frame, row);
				}
				break;
			}
			for (std::size_t i = 0; i < out.size(); ++i) {
				out[i] = r(phase[i], ramp_next(ramp.value, ramp.step));
			}
			break;
		}
		}
	}

	/// SUPER: a copy's phasor @p ph one sample on at its increment @p copy_inc, sample @p i: FM linear scales the
	/// increment, then the step, then a hard sync's reset, which every copy takes at once.
	/// @return The phase the copy reads at.
	/// @details Inline: called out of line, once per copy per sample, the A9 mispredicted one of its branches on every
	/// call in some runs and not others (one mispredict per copy-sample, SUPER alone on one voice 474 against 385
	/// cycles), as the predictor's state fell; inlined, its slot tests leave the sample loop and the runs agree.
	[[gnu::always_inline]] static P super_step(const M& m, const C& c, const S& st, P& ph, P copy_inc,
	                                           const Inputs<V>& in, std::size_t i) {
		P inc = copy_inc;
		for (std::size_t s = 0; s < kSlots; ++s) {
			if (m.slot[s] == Mode::FM_LINEAR) {
				inc = fm_linear(inc, signal_at(in, s, i), c.slot[s].depth);
			}
		}
		ph = ph + inc;
		for (std::size_t s = 0; s < kSlots; ++s) {
			if (m.slot[s] != Mode::SYNC_HARD) {
				continue;
			}
			// The trigger from the inputs alone, so each copy sees the same one; the state's last values at i = 0.
			if (in.master[s].empty()) {
				const V before = i == 0 ? st.signal_previous[s] : signal_at(in, s, i - 1);
				ph = sync_reset(ph, rising(before, signal_at(in, s, i)));
			}
			else {
				const P before = i == 0 ? st.master_previous[s] : in.master[s][i - 1];
				ph = sync_reset(ph, wrapped(before, in.master[s][i]));
			}
		}
		return ph;
	}

	/// SUPER: a hard sync's last master and signal, carried once every copy has run the block.
	static void super_carry_sync(const M& m, S& st, const Inputs<V>& in, std::size_t n) {
		for (std::size_t s = 0; s < kSlots; ++s) {
			if (m.slot[s] != Mode::SYNC_HARD || n == 0) {
				continue;
			}
			if (in.master[s].empty()) {
				st.signal_previous[s] = signal_at(in, s, n - 1);
			}
			else {
				st.master_previous[s] = in.master[s][n - 1];
			}
		}
	}

	/// SUPER: copy reads added to @p out at @p gain (@p first: written, not added), each blended first against its dry
	/// phasor's read by @p phasor_wet when @p dry_phase is given.
	template <Shape Sh>
	static void super_add_each(const C& c, std::span<V> out, std::span<const P> phase, std::span<const P> dry_phase,
	                           V phasor_wet, V gain, bool first) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		for (std::size_t i = 0; i < out.size(); ++i) {
			V y = read_shape<Sh>(c, phase[i]);
			if (!dry_phase.empty()) {
				const V d = read_shape<Sh>(c, dry_phase[i]);
				y = d + ((y - d) * phasor_wet);
			}
			out[i] = first ? gain * y : out[i] + (gain * y);
		}
	}

	/// SUPER on WAVETABLE_2D: copy @p k's rotated read added into @p out at @p gain, each sample's wet read blended
	/// with its dry one at @p phasor_wet, at the block's frame position (the SCAN offset added, bounded); its wraps
	/// recorded per 64-sample span at gain × the read's weight, and each span's fix-up added into the sum (the call's
	/// first sample's previous half into the held sample). The sum is delayed once, by the caller.
	static void super_add_rotated(const M& m, const C& c, S& st, std::size_t k, std::span<V> out,
	                              std::span<const P> phase, std::span<const P> dry_phase, V phasor_wet, V gain,
	                              bool first, PositionRamp<V> ramp, const Inputs<V>& in) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		constexpr std::size_t kSpan = 64;
		deluge::contract::audit(out.size() <= 65536); // WrapEvent::index
		const WavetableReader r = wavetable_reader(m, c);
		const bool dry = !dry_phase.empty();
		P& prev = k == 0 ? st.rot_prev : st.super_rot_prev[k - 1];
		P& prev_dry = k == 0 ? st.rot_prev_dry : st.super_rot_prev_dry[k - 1];
		const V wet_weight = gain * (dry ? phasor_wet : V{1.f});
		const V dry_weight = gain * (V{1.f} - phasor_wet);
		wavetable::WrapEvents<kLanesOf<V>> wet_events;
		wavetable::WrapEvents<kLanesOf<V>> dry_events;
		for (std::size_t s0 = 0; s0 < out.size(); s0 += kSpan) {
			const std::size_t s1 = std::min(out.size(), s0 + kSpan);
			wet_events.clear();
			dry_events.clear();
			for (std::size_t i = s0; i < s1; ++i) {
				const V position = scan_bound(ramp_next(ramp.value, ramp.step) + scan_offset(m, c, in, i));
				const P p = phase[i];
				if (wavetable::any_wrap<V>(prev, p)) [[unlikely]] {
					record_wraps(wet_events, prev, p, i, position, wet_weight);
				}
				prev = p;
				V y = rotated_read(r, c, p, position);
				if (dry) {
					const P q = dry_phase[i];
					if (wavetable::any_wrap<V>(prev_dry, q)) [[unlikely]] {
						record_wraps(dry_events, prev_dry, q, i, position, dry_weight);
					}
					prev_dry = q;
					const V d = rotated_read(r, c, q, position);
					y = d + ((y - d) * phasor_wet);
				}
				out[i] = first ? gain * y : out[i] + (gain * y);
			}
			fix_up(wet_events, r, c, out, st.rot_held);
			fix_up(dry_events, r, c, out, st.rot_held);
		}
		if (!dry) {
			prev_dry = k == 0 ? st.dry_phase : st.super_dry_phase[k - 1]; // unheard, but current
		}
	}

	/// SUPER on WAVETABLE: one copy's read at the block's frame position (each copy restarts the block's ramp, so every
	/// copy reads the same positions, the SCAN offset added), its dry blend at the same position, added at @p gain.
	static void super_add_wavetable(const M& m, const C& c, std::span<V> out, std::span<const P> phase,
	                                std::span<const P> dry_phase, V phasor_wet, V gain, bool first,
	                                PositionRamp<V> ramp, const Inputs<V>& in) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		const WavetableReader r = wavetable_reader(m, c);
		const bool scan = has_scan(m);
		if (!scan && !any(ramp.step < V{0.f}) && !any(ramp.step > V{0.f})) {
			// The position holds in every lane: its frame and fraction are the block's, resolved once (as read_all).
			const wavetable::Frame<V> frame = wavetable::frame_at<V>(r.row_bytes, r.stored, ramp.value);
			const P row = wavetable::detail::to_u32(r.row_bytes);
			for (std::size_t i = 0; i < out.size(); ++i) {
				V y = r.at_frame(phase[i], frame, row);
				if (!dry_phase.empty()) {
					const V d = r.at_frame(dry_phase[i], frame, row);
					y = d + ((y - d) * phasor_wet);
				}
				out[i] = first ? gain * y : out[i] + (gain * y);
			}
			return;
		}
		for (std::size_t i = 0; i < out.size(); ++i) {
			V position = ramp_next(ramp.value, ramp.step);
			if (scan) {
				position = clamp_unit(position + scan_offset(m, c, in, i));
			}
			V y = r(phase[i], position);
			if (!dry_phase.empty()) {
				const V d = r(dry_phase[i], position);
				y = d + ((y - d) * phasor_wet);
			}
			out[i] = first ? gain * y : out[i] + (gain * y);
		}
	}

	/// super_add_each, the shape dispatched once.
	static void super_add(const M& m, const C& c, std::span<V> out, std::span<const P> phase,
	                      std::span<const P> dry_phase, V phasor_wet, V gain, bool first) {
		switch (m.shape) {
		case Shape::SAW:
			super_add_each<Shape::SAW>(c, out, phase, dry_phase, phasor_wet, gain, first);
			break;
		case Shape::TRIANGLE:
			super_add_each<Shape::TRIANGLE>(c, out, phase, dry_phase, phasor_wet, gain, first);
			break;
		case Shape::SINE:
			super_add_each<Shape::SINE>(c, out, phase, dry_phase, phasor_wet, gain, first);
			break;
		case Shape::PULSE:
			super_add_each<Shape::PULSE>(c, out, phase, dry_phase, phasor_wet, gain, first);
			break;
		case Shape::WAVETABLE: // refused beside SUPER (modes_allowed)
			[[fallthrough]];
		case Shape::WAVETABLE_2D:
			deluge::contract::audit(false);
			break;
		}
	}

	/// SUPER: copy @p k's phasor pass into @p phase, and its dry phasor's into @p dry_phase (when given) while another
	/// phasor warp is on (@p other_phasor), so the dry phasors run as the plain oscillator's does.
	static void super_advance(const M& m, const C& c, S& st, std::size_t k, std::span<P> phase, std::span<P> dry_phase,
	                          bool other_phasor, const Inputs<V>& in) {
		P& ph = k == 0 ? st.phase : st.super_phase[k - 1];
		P& dry = k == 0 ? st.dry_phase : st.super_dry_phase[k - 1];
		const P inc = super_increment(c, k);
		for (std::size_t i = 0; i < phase.size(); ++i) {
			if (other_phasor) {
				dry = dry + inc;
				if (!dry_phase.empty()) {
					dry_phase[i] = dry;
				}
			}
			phase[i] = super_step(m, c, st, ph, inc, in, i);
		}
	}

	/// The read-domain warps' passes over @p phase, in slot order, each at its wet.
	static void read_warps(const M& m, const C& c, std::span<P> phase, const Inputs<V>& in) {
		for (std::size_t s = 0; s < kSlots; ++s) {
			if (!is_read_warp(m.slot[s])) {
				continue;
			}
			const bool partial = any(c.slot[s].wet < V{1.f});
			for (std::size_t i = 0; i < phase.size(); ++i) {
				const P w = warp_read(m, c, s, phase[i], signal_at(in, s, i));
				phase[i] = partial ? toward(phase[i], w, c.slot[s].wet) : w;
			}
		}
	}

	/// SUPER, copy-major over the one @p phase buffer: each copy's phasor pass, the other slot's read warp, then its
	/// read added to @p out at its gain. A phasor warp below full wet blends per copy against that copy's dry phasor
	/// (in @p dry_phase), so one copy is the plain oscillator bit for bit.
	static void render_super(const M& m, const C& c, S& st, std::span<V> out, std::span<P> phase, const Inputs<V>& in,
	                         std::span<P> dry_phase, PositionRamp<V> ramp = {}) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		const bool wavetable = m.shape == Shape::WAVETABLE || m.shape == Shape::WAVETABLE_2D;
		if constexpr (std::same_as<V, f32>) {
			// One voice's copies in lanes win where each copy does work beside its read (a read warp, feedback): the
			// copies' arithmetic shares the vector instructions. SUPER alone, or beside a phasor or output warp, keeps
			// the copy-major passes: the lanes' per-sample loop waits on the vector pipeline more than it saves.
			// (A wavetable's copies keep the copy-major passes: its read takes the block's position.)
			if (!wavetable && (is_read_warp(m.slot[0]) || is_read_warp(m.slot[1]))) {
				SuperLanes<V>::render(m, c, st, out, in);
				return;
			}
		}
		if (m.feedback_slot >= 0) {
			render_super_fused(m, c, st, out, in);
			return;
		}
		bool other_phasor = false;
		V phasor_wet{1.f};
		for (std::size_t s = 0; s < kSlots; ++s) {
			if (is_phasor_warp(m.slot[s]) && m.slot[s] != Mode::SUPER) {
				other_phasor = true;
				phasor_wet = phasor_wet * c.slot[s].wet;
			}
		}
		const bool blend = any(phasor_wet < V{1.f});
		deluge::contract::audit(!blend || dry_phase.size() == out.size());
		const std::span<P> dry = blend ? dry_phase : std::span<P>{};
		const std::size_t count = std::clamp<std::size_t>(m.super_count, 1, kSuperCopies);
		for (std::size_t k = 0; k < count; ++k) {
			super_advance(m, c, st, k, phase, dry, other_phasor, in);
			read_warps(m, c, phase, in);
			if (m.shape == Shape::WAVETABLE_2D) {
				super_add_rotated(m, c, st, k, out, phase, dry, phasor_wet, super_gain(c, k), k == 0, ramp, in);
			}
			else if (wavetable) {
				super_add_wavetable(m, c, out, phase, dry, phasor_wet, super_gain(c, k), k == 0, ramp, in);
			}
			else {
				super_add(m, c, out, phase, dry, phasor_wet, super_gain(c, k), k == 0);
			}
		}
		super_carry_sync(m, st, in, out.size());
		if (m.shape == Shape::WAVETABLE_2D) {
			// The copies' sum, one sample late (B1), so each copy's fix-up landed in samples this call owns.
			V carry = st.rot_held;
			for (V& o : out) {
				std::swap(o, carry);
			}
			st.rot_held = carry;
		}
	}

	/// The read-domain warps of @p q at sample @p i in slot order, a feedback slot's from the last two outputs.
	[[nodiscard]] static P warp_fused(const M& m, const C& c, const S& st, P q, const Inputs<V>& in, std::size_t i,
	                                  const std::array<bool, kSlots>& partial) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		for (std::size_t s = 0; s < kSlots; ++s) {
			if (m.feedback_slot == static_cast<int>(s)) {
				const P w = pm(q, (st.feedback1 + st.feedback2) * V{0.5f}, c.slot[s].depth);
				q = partial[s] ? toward(q, w, c.slot[s].wet) : w;
			}
			else if (is_read_warp(m.slot[s])) {
				const P w = warp_read(m, c, s, q, signal_at(in, s, i));
				q = partial[s] ? toward(q, w, c.slot[s].wet) : w;
			}
		}
		return q;
	}

	/// SUPER beside a feedback slot, per sample: every copy steps, warps and reads, and the sum is the sample fed back.
	/// The other slot is the feedback, so there is no other phasor warp and no dry phasor.
	static void render_super_fused(const M& m, const C& c, S& st, std::span<V> out, const Inputs<V>& in) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		const std::array<bool, kSlots> partial{any(c.slot[0].wet < V{1.f}), any(c.slot[1].wet < V{1.f})};
		const std::size_t count = std::clamp<std::size_t>(m.super_count, 1, kSuperCopies);
		std::array<P, kSuperCopies> inc{};
		for (std::size_t k = 0; k < count; ++k) {
			inc[k] = super_increment(c, k);
		}
		for (std::size_t i = 0; i < out.size(); ++i) {
			V y{0.f};
			for (std::size_t k = 0; k < count; ++k) {
				P& ph = k == 0 ? st.phase : st.super_phase[k - 1];
				const V r = read(m, c, warp_fused(m, c, st, super_step(m, c, st, ph, inc[k], in, i), in, i, partial));
				y = k == 0 ? super_gain(c, k) * r : y + (super_gain(c, k) * r);
			}
			st.feedback2 = st.feedback1;
			st.feedback1 = y;
			out[i] = y;
		}
	}

	/// Lane @p l of @p v.
	[[nodiscard]] static f32 lane_of(V v, std::size_t l) {
		if constexpr (std::same_as<V, f32>) {
			return v;
		}
		else {
			return v.get(l);
		}
	}
	/// Lane @p l of @p p.
	[[nodiscard]] static uint32_t lane_of(P p, std::size_t l) {
		if constexpr (std::same_as<P, uint32_t>) {
			return p;
		}
		else {
			return p.get(l);
		}
	}
	/// Adds @p x to lane @p l of @p v.
	static void add_to_lane(V& v, std::size_t l, f32 x) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		if constexpr (std::same_as<V, f32>) {
			v = v + x;
		}
		else {
			v.set(l, v.get(l) + x);
		}
	}

	/// WAVETABLE_2D's read at phase @p p and frame position @p position (§1.2).
	[[nodiscard]] [[gnu::always_inline]] static V rotated_read(const WavetableReader& r, const C& c, P p, V position) {
		return r(wavetable::rotated_x<V>(p, c.rot_cos_minus_1), wavetable::rotated_y<V>(p, position, c.rot_sin));
	}

	/// Lane @p l's step at the wrap at frame position @p position: v(u = −½) − v(u = +½), each x the phase offset
	/// u·(cos θ − 1) from the cycle's boundary, so at θ = 0 both sides are the same point and the step is exactly 0.
	[[nodiscard]] static f32 wrap_step(const WavetableReader& r, const C& c, std::size_t l, f32 position) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		const f32 cm1 = lane_of(c.rot_cos_minus_1, l);
		const f32 sin = lane_of(c.rot_sin, l);
		const auto read_at = [&](f32 u) {
			const uint32_t x = wavetable::small_phase_of<f32>(u * cm1);
			const f32 y = wavetable::mirror_unit(mul_add(position, u, sin));
			return wavetable::read_flat<f32>(r.base, lane_of(r.band, l), lane_of(r.bits, l), lane_of(r.row_bytes, l),
			                                 r.stored, x, y)
			       * lane_of(r.gain, l);
		};
		return read_at(-0.5f) - read_at(0.5f);
	}

	/// Records each lane's wrap from @p prev to @p now at sample @p i into @p events, at @p weight's lane share.
	static void record_wraps(wavetable::WrapEvents<kLanesOf<V>>& events, P prev, P now, std::size_t i, V position,
	                         V weight) {
		for (std::size_t l = 0; l < kLanesOf<V>; ++l) {
			const uint32_t a = lane_of(prev, l);
			const uint32_t b = lane_of(now, l);
			const int kind = wavetable::wrap_kind(a, b);
			if (kind != 0) {
				events.add(static_cast<uint8_t>(l), {.index = static_cast<uint16_t>(i),
				                                     .lane = static_cast<uint8_t>(l),
				                                     .sign = static_cast<int8_t>(kind),
				                                     .tau = wavetable::wrap_tau(a, b),
				                                     .weight = lane_of(weight, l),
				                                     .y = lane_of(position, l)});
			}
		}
	}

	/// The BLEP fix-up (§2.4): each event's step D·sign·weight adds next_blep(τ) to its sample and this_blep(τ) to the
	/// one before (@p held when that is the previous call's last).
	static void fix_up(const wavetable::WrapEvents<kLanesOf<V>>& events, const WavetableReader& r, const C& c,
	                   std::span<V> out, V& held) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		for (std::size_t l = 0; l < kLanesOf<V>; ++l) {
			for (const wavetable::WrapEvent& e : events.of(static_cast<uint8_t>(l))) {
				const f32 h = wrap_step(r, c, l, e.y) * static_cast<f32>(e.sign) * e.weight;
				add_to_lane(out[e.index], l, h * next_blep(e.tau));
				add_to_lane(e.index == 0 ? held : out[e.index - 1U], l, h * this_blep(e.tau));
			}
		}
	}

	/// One span of WAVETABLE_2D's wet read, [@p s0, @p s1), under a feedback slot: the phase depends on the last
	/// output, so each sample's wrap is checked as it comes. The previous read phase and the rotation are held in
	/// locals (through `st` and `c` the compiler reloaded them every sample, as the output's stores may alias them).
	static void rotated_fused_span(const M& m, const C& c, S& st, const WavetableReader& r, std::span<V> out,
	                               std::span<const P> phase, const Inputs<V>& in,
	                               const std::array<bool, kSlots>& partial, PositionRamp<V>& ramp,
	                               wavetable::WrapEvents<kLanesOf<V>>& events, V weight, std::size_t s0,
	                               std::size_t s1) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		const WavetableReader reader = r;
		const V cos_minus_1 = c.rot_cos_minus_1;
		const V sin = c.rot_sin;
		PositionRamp<V> local = ramp;
		P prev = st.rot_prev;
		for (std::size_t i = s0; i < s1; ++i) {
			const V position = scan_bound(ramp_next(local.value, local.step) + scan_offset(m, c, in, i));
			const P p = warp_fused(m, c, st, phase[i], in, i, partial);
			if (wavetable::any_wrap<V>(prev, p)) [[unlikely]] {
				record_wraps(events, prev, p, i, position, weight);
			}
			prev = p;
			const V v = reader(wavetable::rotated_x<V>(p, cos_minus_1), wavetable::rotated_y<V>(p, position, sin));
			st.feedback2 = st.feedback1;
			st.feedback1 = v;
			out[i] = v;
		}
		st.rot_prev = prev;
		ramp = local;
	}

	/// Sample @p i's read phase: the phasor @p phasor stepped once (kInline: no slot, so the read phase is the phasor
	/// and no pass wrote `phase`), or the phasor pass's.
	template <bool kInline>
	[[nodiscard]] [[gnu::always_inline]] static P span_phase(std::span<const P> phase, std::size_t i, P phasor, P inc) {
		if constexpr (kInline) {
			return phasor + inc;
		}
		else {
			return phase[i];
		}
	}

	/// Records the wraps of samples [@p g, @p ge), replaying their phases (the phasor from @p phasor, or `phase`)
	/// against
	/// @p before and their positions from @p ramp exactly as the read loop stepped them.
	template <bool kInline, bool kHeld>
	[[gnu::noinline]] static void replay_wraps(const M& m, const C& c, const Inputs<V>& in, std::span<const P> phase,
	                                           std::size_t g, std::size_t ge, P before, P phasor, P inc,
	                                           PositionRamp<V> ramp, wavetable::WrapEvents<kLanesOf<V>>& events,
	                                           V weight) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		const V held = ramp.value;
		const bool scan = has_scan(m);
		for (std::size_t i = g; i < ge; ++i) {
			V position = kHeld ? held : ramp_next(ramp.value, ramp.step);
			if (scan) {
				position = scan_bound(position + scan_offset(m, c, in, i));
			}
			const P p = span_phase<kInline>(phase, i, phasor, inc);
			phasor = p;
			if (wavetable::any_wrap<V>(before, p)) {
				record_wraps(events, before, p, i, position, weight);
			}
			before = p;
		}
	}

	/// One span of WAVETABLE_2D's wet read, [@p s0, @p s1), with no feedback. Wraps are tested once per group of eight
	/// samples (a NEON-to-core move stalls the A9 each time); a group with one replays to record it, as a per-sample
	/// test would. With no slots (kInline) the phasor steps here, from `st.phase`, and its phase is written to @p phase
	/// as the phasor pass would (a hard sync's master reads it); a held position (kHeld) is one value for the span.
	template <bool kInline, bool kHeld>
	static void rotated_span(const M& m, const C& c, const Inputs<V>& in, S& st, const WavetableReader& r,
	                         std::span<V> out, std::span<P> phase, PositionRamp<V>& ramp,
	                         wavetable::WrapEvents<kLanesOf<V>>& events, V weight, std::size_t s0, std::size_t s1) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		constexpr std::size_t kWrapGroup = 8;
		const WavetableReader reader = r;
		const V cos_minus_1 = c.rot_cos_minus_1;
		const V sin = c.rot_sin;
		const P inc = c.inc;
		PositionRamp<V> local = ramp;
		const V held = local.value;
		P prev = st.rot_prev;
		P phasor = st.phase;
		for (std::size_t g = s0; g < s1; g += kWrapGroup) {
			const std::size_t ge = std::min(s1, g + kWrapGroup);
			const PositionRamp<V> group_ramp = local;
			const P group_prev = prev;
			const P group_phasor = phasor;
			P wrapped{uint32_t{0}};
			for (std::size_t i = g; i < ge; ++i) {
				V position = kHeld ? held : ramp_next(local.value, local.step);
				if constexpr (!kHeld && !kInline) {
					position = scan_bound(
					    position + scan_offset(m, c, in, i)); // 0 without a SCAN slot (bound: the identity then)
				}
				const P p = span_phase<kInline>(phase, i, phasor, inc);
				if constexpr (kInline) {
					phasor = p;
					phase[i] = p;
				}
				wrapped = wrapped | wavetable::wrap_mask<V>(prev, p);
				prev = p;
				out[i] = reader(wavetable::rotated_x<V>(p, cos_minus_1), wavetable::rotated_y<V>(p, position, sin));
			}
			if (wavetable::any_set<V>(wrapped)) [[unlikely]] {
				replay_wraps<kInline, kHeld>(m, c, in, phase, g, ge, group_prev, group_phasor, inc, group_ramp, events,
				                             weight);
			}
		}
		if constexpr (kInline) {
			st.phase = phasor;
		}
		st.rot_prev = prev;
		ramp = local;
	}

	/// A phasor warp's dry read over [@p s0, @p s1), blended into @p out at @p phasor_wet, its wraps recorded at
	/// @p weight.
	static void rotated_dry_span(const M& m, const C& c, const Inputs<V>& in, S& st, const WavetableReader& r,
	                             std::span<V> out, std::span<const P> dry_phase, PositionRamp<V>& ramp,
	                             wavetable::WrapEvents<kLanesOf<V>>& events, V weight, V phasor_wet, std::size_t s0,
	                             std::size_t s1) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		for (std::size_t i = s0; i < s1; ++i) {
			const V position = scan_bound(ramp_next(ramp.value, ramp.step) + scan_offset(m, c, in, i));
			const P p = dry_phase[i];
			if (wavetable::any_wrap<V>(st.rot_prev_dry, p)) [[unlikely]] {
				record_wraps(events, st.rot_prev_dry, p, i, position, weight);
			}
			st.rot_prev_dry = p;
			const V d = rotated_read(r, c, p, position);
			out[i] = d + ((out[i] - d) * phasor_wet);
		}
	}

	/// WAVETABLE_2D's read, after the phasor pass (and the read warps, unless a feedback slot fuses them): in spans of
	/// 64, the read recording each lane's wraps, a phasor warp's dry blend with its own, the fix-up; then the whole
	/// call one sample late through the state's held sample (B1), so a fix-up never reaches a sample handed on.
	static void render_rotated(const M& m, const C& c, S& st, std::span<V> out, std::span<P> phase,
	                           std::span<const P> dry_phase, const Inputs<V>& in, PositionRamp<V> ramp, V phasor_wet,
	                           bool inline_phase = false) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		constexpr std::size_t kRotatedSpan = 64;
		const WavetableReader r = wavetable_reader(m, c);
		const bool dry = any(phasor_wet < V{1.f});
		const bool fused = m.feedback_slot >= 0;
		deluge::contract::audit(!dry || dry_phase.size() >= out.size());
		deluge::contract::audit(out.size() <= 65536); // WrapEvent::index
		const std::array<bool, kSlots> partial{any(c.slot[0].wet < V{1.f}), any(c.slot[1].wet < V{1.f})};
		const V wet_weight = dry ? phasor_wet : V{1.f};
		const V dry_weight = V{1.f} - phasor_wet;
		PositionRamp<V> dry_ramp = ramp;
		wavetable::WrapEvents<kLanesOf<V>> wet_events;
		wavetable::WrapEvents<kLanesOf<V>> dry_events;
		for (std::size_t s0 = 0; s0 < out.size(); s0 += kRotatedSpan) {
			const std::size_t s1 = std::min(out.size(), s0 + kRotatedSpan);
			wet_events.clear();
			dry_events.clear();
			const bool held = !has_scan(m) && !any(ramp.step < V{0.f}) && !any(ramp.step > V{0.f});
			if (fused) {
				rotated_fused_span(m, c, st, r, out, phase, in, partial, ramp, wet_events, wet_weight, s0, s1);
			}
			else if (inline_phase) {
				(held ? rotated_span<true, true> : rotated_span<true, false>)(m, c, in, st, r, out, phase, ramp,
				                                                              wet_events, wet_weight, s0, s1);
			}
			else {
				(held ? rotated_span<false, true> : rotated_span<false, false>)(m, c, in, st, r, out, phase, ramp,
				                                                                wet_events, wet_weight, s0, s1);
			}
			if (dry) {
				rotated_dry_span(m, c, in, st, r, out, dry_phase, dry_ramp, dry_events, dry_weight, phasor_wet, s0, s1);
			}
			fix_up(wet_events, r, c, out, st.rot_held);
			fix_up(dry_events, r, c, out, st.rot_held);
		}
		if (!dry) {
			st.rot_prev_dry = st.dry_phase; // unheard, but current, for when a blend starts
		}
		V carry = st.rot_held;
		for (V& o : out) {
			std::swap(o, carry);
		}
		st.rot_held = carry;
	}

	/// The read-domain warps and the read as one per-sample loop, for a feedback slot. Feedback is the mean of the last
	/// two outputs, which keeps it from hunting at high depth.
	static void read_fused(const M& m, const C& c, S& st, std::span<V> out, std::span<const P> phase,
	                       const Inputs<V>& in, PositionRamp<V> ramp) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		const std::array<bool, kSlots> partial{any(c.slot[0].wet < V{1.f}), any(c.slot[1].wet < V{1.f})};
		const bool table = m.shape == Shape::WAVETABLE;
		for (std::size_t i = 0; i < out.size(); ++i) {
			const V position = table ? clamp_unit(ramp_next(ramp.value, ramp.step) + scan_offset(m, c, in, i)) : V{0.f};
			const V y = read(m, c, warp_fused(m, c, st, phase[i], in, i, partial), position);
			st.feedback2 = st.feedback1;
			st.feedback1 = y;
			out[i] = y;
		}
	}
};

/// SUPER for one voice (f32), its copies in the lanes of two packs (copies 0–3, then 4–6): per sample, the modulator
/// and master broadcast, each pack's phasor step, the other slot's read warp or feedback, the read, its dry blend and
/// gains, then the lanes summed in copy order, the order the copy-major path adds them. Each lane takes the scalar
/// arithmetic, so the output is the copy-major path's bit for bit.
/// @tparam V f32: one voice. (A template, so the copy-major path names it before it is complete.)
template <class V>
struct SuperLanes {
	static_assert(std::same_as<V, f32>, "a pack's lanes are its voices, not its copies");
	using V4 = Pack<f32, 4>;
	using P4 = U32Pack<4>;
	using R4 = OscRender<V4>;
	static constexpr std::size_t kPacks = 2;

	/// The values that hold for the block, per pack: each copy's increment and gain, and its phasor and dry phasor.
	struct Packs {
		std::array<P4, kPacks> inc{};
		std::array<V4, kPacks> gain{};
		std::array<P4, kPacks> phase{};
		std::array<P4, kPacks> dry{};
	};

	/// What every copy reads for one sample: each slot's modulator, a hard sync's reset, the feedback signal.
	struct Shared {
		std::array<V4, 2> signal{};
		std::array<Mask<4>, 2> reset{};
		V4 feedback{};
	};

	/// The block's settings every sample reads.
	struct Setup {
		std::size_t count = 1;         ///< The copies.
		bool other_phasor = false;     ///< A phasor warp beside SUPER: the dry phasors run.
		bool blend = false;            ///< Its wet is below 1: each copy blends against its dry phasor.
		V4 phasor_wet{1.f};            ///< That wet.
		std::array<bool, 2> partial{}; ///< Each slot's wet below 1.
	};

	/// Kept out of line, so the one-voice oscillator's other paths compile as they did without it.
	[[gnu::noinline]] static void render(const OscModes& m, const OscBlockT<f32>& c, OscStateT<f32>& st,
	                                     std::span<f32> out, const Inputs<f32>& in) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		OscBlockT<V4> c4;
		for (std::size_t l = 0; l < 4; ++l) {
			dsp::set_lane(c4, l, c);
		}
		Setup u;
		u.count = std::clamp<std::size_t>(m.super_count, 1, kSuperCopies);
		f32 phasor_wet = 1.f;
		for (std::size_t s = 0; s < 2; ++s) {
			if (is_phasor_warp(m.slot[s]) && m.slot[s] != Mode::SUPER) {
				u.other_phasor = true;
				phasor_wet = phasor_wet * c.slot[s].wet;
			}
			u.partial[s] = c.slot[s].wet < 1.f;
		}
		u.blend = phasor_wet < 1.f;
		u.phasor_wet = V4{phasor_wet};
		Packs p;
		for (std::size_t k = 0; k < u.count; ++k) {
			p.inc[k / 4].set(k % 4, super_increment(c, k));
			p.gain[k / 4].set(k % 4, super_gain(c, k));
			p.phase[k / 4].set(k % 4, k == 0 ? st.phase : st.super_phase[k - 1]);
			p.dry[k / 4].set(k % 4, k == 0 ? st.dry_phase : st.super_dry_phase[k - 1]);
		}
		switch (m.shape) {
		case Shape::SAW:
			render_shape<Shape::SAW>(m, c4, st, p, u, out, in);
			break;
		case Shape::TRIANGLE:
			render_shape<Shape::TRIANGLE>(m, c4, st, p, u, out, in);
			break;
		case Shape::SINE:
			render_shape<Shape::SINE>(m, c4, st, p, u, out, in);
			break;
		case Shape::PULSE:
			render_shape<Shape::PULSE>(m, c4, st, p, u, out, in);
			break;
		case Shape::WAVETABLE: // refused beside SUPER (modes_allowed)
			[[fallthrough]];
		case Shape::WAVETABLE_2D:
			deluge::contract::audit(false);
			break;
		}
		st.phase = p.phase[0].get(0);
		st.dry_phase = p.dry[0].get(0);
		for (std::size_t k = 1; k < u.count; ++k) {
			st.super_phase[k - 1] = p.phase[k / 4].get(k % 4);
			st.super_dry_phase[k - 1] = p.dry[k / 4].get(k % 4);
		}
		OscRender<f32>::super_carry_sync(m, st, in, out.size());
	}

	/// What every copy reads at sample @p i: the modulators broadcast, a hard sync's reset, the feedback signal.
	[[nodiscard]] static Shared shared_at(const OscModes& m, const OscStateT<f32>& st, const Inputs<f32>& in,
	                                      std::size_t i) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		const auto signal_at = [&](std::size_t s, std::size_t at) {
			return in.signal[s].empty() ? 0.f : in.signal[s][at];
		};
		Shared sh;
		for (std::size_t s = 0; s < 2; ++s) {
			sh.signal[s] = V4{signal_at(s, i)};
			if (m.slot[s] != Mode::SYNC_HARD) {
				continue;
			}
			if (in.master[s].empty()) {
				const f32 before = i == 0 ? st.signal_previous[s] : signal_at(s, i - 1);
				sh.reset[s] = rising(V4{before}, V4{signal_at(s, i)});
			}
			else {
				const uint32_t before = i == 0 ? st.master_previous[s] : in.master[s][i - 1];
				sh.reset[s] = wrapped(P4{before}, P4{in.master[s][i]});
			}
		}
		sh.feedback = V4{(st.feedback1 + st.feedback2) * 0.5f};
		return sh;
	}

	/// The block, sample by sample, the shape dispatched once.
	template <Shape Sh>
	static void render_shape(const OscModes& m, const OscBlockT<V4>& c4, OscStateT<f32>& st, Packs& p, const Setup& u,
	                         std::span<f32> out, const Inputs<f32>& in) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		const std::size_t packs = (u.count + 3) / 4;
		for (std::size_t i = 0; i < out.size(); ++i) {
			const Shared sh = shared_at(m, st, in, i);
			std::array<V4, kPacks> y{};
			for (std::size_t j = 0; j < packs; ++j) {
				y[j] = pack_sample<Sh>(m, c4, p, j, sh, u);
			}
			f32 sum = y[0].get(0);
			for (std::size_t k = 1; k < u.count; ++k) {
				sum = sum + y[k / 4].get(k % 4);
			}
			if (m.feedback_slot >= 0) {
				st.feedback2 = st.feedback1;
				st.feedback1 = sum;
			}
			out[i] = sum;
		}
	}

	/// Pack @p j's sample: its phasor step and resets, the read warps or feedback, the read, its dry blend, its gains.
	template <Shape Sh>
	[[nodiscard]] static V4 pack_sample(const OscModes& m, const OscBlockT<V4>& c4, Packs& p, std::size_t j,
	                                    const Shared& sh, const Setup& u) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		P4 inc = p.inc[j];
		for (std::size_t s = 0; s < 2; ++s) {
			if (m.slot[s] == Mode::FM_LINEAR) {
				inc = fm_linear(inc, sh.signal[s], c4.slot[s].depth);
			}
		}
		if (u.other_phasor) {
			p.dry[j] = p.dry[j] + p.inc[j];
		}
		p.phase[j] = p.phase[j] + inc;
		for (std::size_t s = 0; s < 2; ++s) {
			if (m.slot[s] == Mode::SYNC_HARD) {
				p.phase[j] = sync_reset(p.phase[j], sh.reset[s]);
			}
		}
		P4 q = p.phase[j];
		for (std::size_t s = 0; s < 2; ++s) {
			if (m.feedback_slot == static_cast<int>(s)) {
				const P4 w = pm(q, sh.feedback, c4.slot[s].depth);
				q = u.partial[s] ? toward(q, w, c4.slot[s].wet) : w;
			}
			else if (is_read_warp(m.slot[s])) {
				const P4 w = R4::warp_read(m, c4, s, q, sh.signal[s]);
				q = u.partial[s] ? toward(q, w, c4.slot[s].wet) : w;
			}
		}
		V4 y = R4::template read_shape<Sh>(c4, q);
		if (u.blend) {
			const V4 d = R4::template read_shape<Sh>(c4, p.dry[j]);
			y = d + ((y - d) * u.phasor_wet);
		}
		return p.gain[j] * y;
	}
};
} // namespace detail

/// @brief Renders @p out (render-rate samples) under @p modes from @p block, carrying @p state; @p phase is scratch
/// of at least out.size(), and @p dry_phase too when a phasor slot's wet is below 1 in some lane (SUPER's own wet
/// needs none).
template <class V>
void render_osc(const OscModes& modes, const OscBlockT<V>& block, OscStateT<V>& state, std::span<V> out,
                std::span<U32Of<V>> phase, const Inputs<V>& in, std::span<U32Of<V>> dry_phase = {},
                RampWindow window = {}) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	using R = detail::OscRender<V>;
	using P = U32Of<V>;
	deluge::contract::audit(phase.size() >= out.size());
	phase = phase.first(out.size());
	if (!dry_phase.empty()) {
		deluge::contract::audit(dry_phase.size() >= out.size());
		dry_phase = dry_phase.first(out.size());
	}
	const bool table = modes.shape == Shape::WAVETABLE || modes.shape == Shape::WAVETABLE_2D;
	if (table && (modes.table == nullptr || (super_slot(modes) >= 0 && !modes_allowed(modes)))) {
		// No table: silence, and nothing reads through the null view. A SUPER the modes refuse (beside feedback) is
		// silent too, should it arrive, not an unwritten block.
		std::ranges::fill(out, V{0.f});
		return;
	}
	PositionRamp<V> ramp{};
	if (table) {
		const std::size_t length = window.length == 0 ? out.size() : window.length;
		if (window.offset == 0) {
			// A resting position (negative) starts at its target, so a note does not sweep in from frame 0.
			ramp.value = select(state.position < V{0.f}, block.position, state.position);
			ramp.step = ramp_step(block.position, ramp.value, ramp_inverse(length));
			state.position_step = ramp.step;
		}
		else {
			ramp.value = state.position; // a later call in the block continues its ramp
			ramp.step = state.position_step;
		}
		if (window.offset + out.size() >= length) {
			state.position = block.position; // the block's end: its target exactly
		}
		else {
			V value = ramp.value; // where this call leaves the ramp, as ramp_next steps it
			for (std::size_t i = 0; i < out.size(); ++i) {
				value = value + ramp.step;
			}
			state.position = value;
		}
	}
	if (super_slot(modes) >= 0) {
		R::render_super(modes, block, state, out, phase, in, dry_phase, ramp);
	}
	else {
		const bool slotless = modes.slot[0] == Mode::OFF && modes.slot[1] == Mode::OFF && modes.feedback_slot < 0;
		if (modes.shape == Shape::WAVETABLE_2D && slotless) {
			// No slot: the rotated read steps the phasor itself, as the advance pass would with nothing to do.
			R::render_rotated(modes, block, state, out, phase, dry_phase, in, ramp, V{1.f}, true);
		}
		else {
			R::advance(modes, block, state, phase, in, dry_phase);
		}
		if (modes.shape == Shape::WAVETABLE_2D && slotless) {
			// rendered above
		}
		else if (modes.shape == Shape::WAVETABLE_2D) {
			if (modes.feedback_slot < 0) {
				R::read_warps(modes, block, phase, in);
			}
			V wet{1.f};
			for (std::size_t s = 0; s < R::kSlots; ++s) {
				if (is_phasor_warp(modes.slot[s])) {
					wet = wet * block.slot[s].wet;
				}
			}
			R::render_rotated(modes, block, state, out, phase, dry_phase, in, ramp, wet);
		}
		else if (modes.feedback_slot >= 0) {
			R::read_fused(modes, block, state, out, phase, in, ramp);
		}
		else {
			for (std::size_t s = 0; s < R::kSlots; ++s) {
				if (is_read_warp(modes.slot[s])) {
					const bool partial = any(block.slot[s].wet < V{1.f});
					for (std::size_t i = 0; i < phase.size(); ++i) {
						const P w = R::warp_read(modes, block, s, phase[i], R::signal_at(in, s, i));
						phase[i] = partial ? toward(phase[i], w, block.slot[s].wet) : w;
					}
				}
			}
			R::read_all(modes, block, out, phase, ramp, in);
		}
		// The phasor warps compose into one phasor: they blend, together, against the dry phasor's read
		V phasor_wet{1.f};
		for (std::size_t s = 0; s < R::kSlots; ++s) {
			if (is_phasor_warp(modes.slot[s])) {
				phasor_wet = phasor_wet * block.slot[s].wet;
			}
		}
		if (modes.shape != Shape::WAVETABLE_2D && any(phasor_wet < V{1.f})) { // 2D blends in render_rotated
			deluge::contract::audit(dry_phase.size() == out.size());
			if (table) {
				const typename R::WavetableReader r = R::wavetable_reader(modes, block);
				PositionRamp<V> dry = ramp;
				for (std::size_t i = 0; i < out.size(); ++i) {
					const V position = ramp_next(dry.value, dry.step) + R::scan_offset(modes, block, in, i);
					const V d = r(dry_phase[i], R::clamp_unit(position));
					out[i] = d + ((out[i] - d) * phasor_wet);
				}
			}
			else {
				for (std::size_t i = 0; i < out.size(); ++i) {
					const V d = R::read(modes, block, dry_phase[i]);
					out[i] = d + ((out[i] - d) * phasor_wet);
				}
			}
		}
	}
	for (std::size_t s = 0; s < R::kSlots; ++s) {
		if (is_output_warp(modes.slot[s])) {
			const bool partial = any(block.slot[s].wet < V{1.f});
			for (std::size_t i = 0; i < out.size(); ++i) {
				const V w = R::warp_output(modes, block, s, out[i], R::signal_at(in, s, i));
				out[i] = partial ? out[i] + ((w - out[i]) * block.slot[s].wet) : w;
			}
		}
	}
}

/// @brief One oscillator with two warp slots over its own modes, block values and state. See the file's description.
/// @tparam V f32 for one voice, Pack<f32, N> for one per lane.
template <class V>
class Osc {
public:
	using P = U32Of<V>;                      ///< The phase type.
	static constexpr std::size_t kSlots = 2; ///< Warp slots.

	/// @brief Sets the wave. Configure the lanes after. Call it before set_slot when both change: the modes must be
	/// allowed after each call. A change starts the 2D read's wrap detection from the running phasor and its delayed
	/// sample at 0. Under a read warp the read phase is not the phasor, so the first rotated sample after a switch may
	/// still gain or lose one wrap's correction, and the switch itself emits that one zero sample (or, out of 2D,
	/// drops the held one): a switch mid-note is a discontinuity either way.
	void set_shape(Shape shape) {
		if (shape != modes_.shape) {
			state_.rot_prev = state_.phase;
			state_.rot_prev_dry = state_.dry_phase;
			state_.super_rot_prev = state_.super_phase;
			state_.super_rot_prev_dry = state_.super_dry_phase;
			state_.rot_held = V{0.f};
		}
		modes_.shape = shape;
		deluge::contract::audit(modes_allowed(modes_));
	}
	/// @brief Sets the render rate. Configure the lanes after.
	void set_rate(Rate rate) { modes_.rate = rate; }
	/// @brief Sets WAVETABLE's table (shared by every lane; it must outlive the oscillator's use of it, and null
	/// renders silence). Configure the lanes after.
	void set_table(const wavetable::View* table) { modes_.table = table; }
	/// @brief Sets slot @p slot's mode; @p feedback (FM_PHASE only, one slot at most) feeds it the output.
	/// Configure the lanes after.
	void set_slot(std::size_t slot, Mode mode, bool feedback = false) {
		deluge::contract::audit(slot < kSlots);
		deluge::contract::audit(!feedback || mode == Mode::FM_PHASE);
		modes_.slot[slot] = mode;
		if (feedback) {
			modes_.feedback_slot = static_cast<int8_t>(slot);
		}
		else if (modes_.feedback_slot == static_cast<int8_t>(slot)) {
			modes_.feedback_slot = -1;
		}
		deluge::contract::audit(modes_allowed(modes_));
	}

	/// @brief SUPER's copy count, 1 to kSuperCopies. Configure the lanes after.
	void set_super_count(std::size_t count) {
		modes_.super_count = static_cast<uint8_t>(count);
		deluge::contract::audit(modes_allowed(modes_));
	}

	/// @brief Lane @p lane's pitch, pulse width and slot amounts, for the current shape, rate and modes.
	void configure(std::size_t lane, const OscSettings& osc, const std::array<SlotSettings, kSlots>& slots) {
		const OscBlockT<f32> b = osc_block(modes_, osc, slots);
		if constexpr (std::same_as<V, f32>) {
			deluge::contract::audit(lane == 0);
			block_ = b;
		}
		else {
			dsp::set_lane(block_, lane, b);
		}
	}

	/// @brief Every lane's phasors and feedback at rest.
	void reset() { state_ = OscStateT<V>{}; }

	/// @brief Renders @p out (render-rate samples) from @p in, using @p phase_scratch (at least out.size()) and, for a
	/// phasor slot below full wet, @p dry_phase_scratch (as long).
	void render(std::span<V> out, std::span<P> phase_scratch, const Inputs<V>& in,
	            std::span<P> dry_phase_scratch = {}) {
		render_osc(modes_, block_, state_, out, phase_scratch, in, dry_phase_scratch);
	}

private:
	OscModes modes_{};
	OscBlockT<V> block_{};
	OscStateT<V> state_{};
};

} // namespace deluge::dsp::fp::warp
