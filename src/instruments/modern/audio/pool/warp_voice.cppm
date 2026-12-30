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
/// @brief The warp engine's voice source as a pool stage: two warped oscillators, noise and ratio sines, mixed at the
/// render rate and decimated once per part.
export module deluge.instruments.modern.audio.pool:warp_voice;

import std.compat;
import deluge.base.contract;
import deluge.dsp.core;
import deluge.dsp.fp.osc;
import deluge.dsp.fp.warp;
import deluge.dsp.fp.wavetable;
import deluge.dsp.vector;
import :bank_shapes;
import :blep_voice;
import :filter_amp_stage;
import :shaper_stage;
import :stage;
import :tone;

namespace deluge::instruments::modern::audio::pool {

namespace warp = dsp::fp::warp;

} // namespace deluge::instruments::modern::audio::pool

export namespace deluge::instruments::modern::audio::pool {

/// @brief Where a warp slot's signal comes from.
enum class Modulator : uint8_t {
	OtherOsc, ///< The other oscillator's dry render (before its own warps); its dry phasor is a hard sync's master.
	Self,     ///< The slot's own output: FM_PHASE only (feedback).
	Noise,    ///< The part's noise; a hard sync resets on its rising crossings.
	Sine,     ///< A sine at the slot's ratio times the oscillator's pitch.
};

/// @brief A slot's sound-level choices.
struct WarpSlotSound {
	warp::Mode mode = warp::Mode::OFF;         ///< Its type and mode.
	Modulator modulator = Modulator::OtherOsc; ///< Its signal; ignored by the modes that read none.
};
/// @brief An oscillator's sound-level choices.
struct WarpOscSound {
	warp::Shape shape = warp::Shape::SAW;     ///< Its wave.
	std::array<WarpSlotSound, 2> slots{};     ///< Its two slots, in order.
	uint8_t super_count = warp::kSuperCopies; ///< SUPER's copies, 1 to warp::kSuperCopies.
	/// WAVETABLE(_2D): the table it reads (shared by every part; it must outlive the sound's use); none is silence.
	const dsp::fp::wavetable::View* table = nullptr;
};
/// @brief The warp voice source's sound-level choices.
struct WarpSound {
	std::array<WarpOscSound, 2> osc{}; ///< The two oscillators.
	bool noise = false;                ///< Noise rendered: mixed, or read by a slot.
	bool dire = false;                 ///< CPU pressure: render at 1× with the warps kept.
	ToneSound tone{};                  ///< The shaper slot's kind and the filter/amp's path.
};

/// @brief The block values for the warp source of each lane of V (a part per lane): what the matrix gives it.
template <class V>
struct WarpPartControlsT {
	std::array<warp::OscSettingsT<V>, 2> osc{};                   ///< Each oscillator's pitch and pulse width.
	std::array<std::array<warp::SlotSettingsT<V>, 2>, 2> slots{}; ///< Each slot's depth, ratio and dry/wet.
	std::array<std::array<V, 2>, 2> sine_ratio{
	    {{V{1.f}, V{1.f}}, {V{1.f}, V{1.f}}}}; ///< A Sine modulator's ratio, 1/16 to 16.
	V level1{1.f};                             ///< Osc 1 in the mix.
	V level2{0.f};                             ///< Osc 2 in the mix.
	V noise_level{0.f};                        ///< Noise in the mix.
};
/// @brief One part's block values for the warp source.
using WarpPartControls = WarpPartControlsT<dsp::f32>;

} // namespace deluge::instruments::modern::audio::pool

namespace deluge::instruments::modern::audio::pool::detail {
/// Whether a slot in @p mode reads its modulator's signal.
[[nodiscard]] constexpr bool reads_signal(warp::Mode mode) {
	return mode == warp::Mode::FM_LINEAR || mode == warp::Mode::FM_PHASE || mode == warp::Mode::SYNC_HARD
	       || mode == warp::Mode::RING || mode == warp::Mode::AM || mode == warp::Mode::SCAN;
}
/// @p slot's mode as @p osc renders it: SCAN off a wavetable shape, or from Self (no signal), does nothing, so it is
/// off, and costs neither the 2× rate nor a dry render.
[[nodiscard]] constexpr warp::Mode resolved_mode(const WarpOscSound& osc, const WarpSlotSound& slot) {
	const bool table_shape = osc.shape == warp::Shape::WAVETABLE || osc.shape == warp::Shape::WAVETABLE_2D;
	if (slot.mode == warp::Mode::SCAN && (!table_shape || slot.modulator == Modulator::Self)) {
		return warp::Mode::OFF;
	}
	return slot.mode;
}
/// @p modes with every slot off.
[[nodiscard]] constexpr warp::OscModes without_slots(warp::OscModes modes) {
	modes.slot = {warp::Mode::OFF, warp::Mode::OFF};
	modes.feedback_slot = -1;
	return modes;
}
} // namespace deluge::instruments::modern::audio::pool::detail

export namespace deluge::instruments::modern::audio::pool {

/// @brief The warp engine's voice source as a pool stage. See the file's description.
/// @details **Shared** holds each oscillator's modes (and its no-slot modes, for its dry render), each slot's
/// modulator, which dry renders the routing needs, and the rate. **Per block**, each part's oscillators' block values,
/// with and without slots, its ratio sines' increments and its mix levels. **State**: both oscillators, both dry
/// renders, the ratio sines' phasors, the noise and the decimator. A block renders in chunks of kChunk output samples
/// from this stage's one static scratch, shared by the lane types, one chunk at a time.
struct WarpStage {
	static constexpr std::size_t kChunk = 32; ///< Output samples per inner render.

	/// @brief The sound's choices, resolved for rendering (warp_shared_for).
	struct Shared {
		std::array<warp::OscModes, 2> osc{warp::OscModes{},
		                                  warp::OscModes{}}; ///< Each oscillator's modes, at the rate.
		std::array<warp::OscModes, 2> dry{warp::OscModes{},
		                                  warp::OscModes{}}; ///< The same with no slots: its dry render.
		std::array<std::array<Modulator, 2>, 2> modulator{}; ///< Each slot's signal.
		std::array<bool, 2> dry_render{};                    ///< Osc k has slots and the other reads it: render it dry.
		std::array<bool, 2> own_is_dry{}; ///< Osc k has no slots and the other reads it: render it first.
		bool noise = false;               ///< Noise rendered.
		warp::Rate rate = warp::Rate::X1; ///< 2× when a slot other than SUPER is on, unless dire.
		bool operator==(const Shared&) const = default;
	};
	template <class V>
	using CoefficientsT = NoCoefficients<V>;

	/// @brief A part's block values over V.
	template <class V>
	struct BlockT {
		std::array<warp::OscBlockT<V>, 2> osc{};                ///< Each oscillator, with its slots.
		std::array<warp::OscBlockT<V>, 2> dry{};                ///< Each oscillator with none.
		std::array<std::array<dsp::U32Of<V>, 2>, 2> sine_inc{}; ///< Each slot's ratio sine, at the render rate.
		V level1{};                                             ///< Osc 1 in the mix.
		V level2{};                                             ///< Osc 2 in the mix.
		V noise_level{};                                        ///< Noise in the mix.
		// NOLINTNEXTLINE(readability-identifier-naming): `fields` is the name set_lane requires.
		static constexpr auto fields = std::tuple{&BlockT::osc,    &BlockT::dry,    &BlockT::sine_inc,
		                                          &BlockT::level1, &BlockT::level2, &BlockT::noise_level};
	};

	/// @brief A part's carried state over V. StateT{} is at rest.
	template <class V>
	struct StateT {
		std::array<warp::OscStateT<V>, 2> osc{};                  ///< Each oscillator.
		std::array<warp::OscStateT<V>, 2> dry{};                  ///< Each oscillator's dry render.
		std::array<std::array<dsp::U32Of<V>, 2>, 2> sine_phase{}; ///< Each slot's ratio sine.
		dsp::U32Of<V> noise{uint32_t{0}};                         ///< The noise generator.
		warp::DecimatorStateT<V> decimator{};                     ///< The 2× → 1× filter.
		// NOLINTNEXTLINE(readability-identifier-naming): `fields` is the name set_lane requires.
		static constexpr auto fields =
		    std::tuple{&StateT::osc, &StateT::dry, &StateT::sine_phase, &StateT::noise, &StateT::decimator};
	};

	[[nodiscard]] static constexpr CoefficientsT<dsp::f32> coefficients(const Shared& /*shared*/,
	                                                                    const NoteOn& /*on*/) {
		return {};
	}
	/// @brief At rest, the noise seeded from the note and the unison part, so a part's noise is its own and the same
	/// each time.
	[[nodiscard]] static constexpr StateT<dsp::f32> start(const Shared& /*shared*/, const NoteOn& on) {
		StateT<dsp::f32> state{};
		state.noise = (std::bit_cast<uint32_t>(on.note) * 2654435761U) ^ ((on.unison_part + 1U) * 0x9E3779B9U);
		return state;
	}

	/// @brief The block values of each lane of V (a part per lane) for @p controls under @p shared; a lane computes
	/// what one part's call does, bit for bit.
	template <class V>
	[[nodiscard]] static BlockT<V> block(const Shared& shared, const WarpPartControlsT<V>& controls) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		BlockT<V> b;
		// 1 or ½: the render rate's frequency, exactly
		const V per_render{1.f / static_cast<dsp::f32>(std::to_underlying(shared.rate))};
		for (std::size_t k = 0; k < 2; ++k) {
			b.osc[k] = warp::osc_block<V>(shared.osc[k], controls.osc[k], controls.slots[k]);
			b.dry[k] = warp::osc_block<V>(shared.dry[k], controls.osc[k], {});
			const V render_frequency =
			    dsp::clamp_lanes(dsp::or_if_nan(controls.osc[k].frequency, 1e-6f), 1e-6f, 0.45f) * per_render;
			for (std::size_t s = 0; s < 2; ++s) {
				const V ratio = dsp::clamp_lanes(dsp::or_if_nan(controls.sine_ratio[k][s], 1.f), 1.f / 16.f, 16.f);
				using dsp::min; // a pack's is its own, found by its argument
				b.sine_inc[k][s] = dsp::increment_of(min(render_frequency * ratio, V{warp::kMaxIncrement}));
			}
		}
		b.level1 = controls.level1;
		b.level2 = controls.level2;
		b.noise_level = controls.noise_level;
		return b;
	}

	/// @brief One block into @p io, in chunks of kChunk.
	template <class V>
	static void render_block(const Shared& shared, const CoefficientsT<V>& /*coefficients*/, const BlockT<V>& block,
	                         StateT<V>& state, std::span<V> io) {
		const std::size_t rate = std::to_underlying(shared.rate);
		for (std::size_t at = 0; at < io.size(); at += kChunk) {
			// The block's frame position ramps over the block, not each chunk (render-rate samples).
			const warp::RampWindow window{.offset = at * rate, .length = io.size() * rate};
			render_chunk(shared, block, state, io.subspan(at, std::min(kChunk, io.size() - at)), window);
		}
	}

private:
	using P1 = uint32_t;
	static constexpr std::size_t kRender = 2 * kChunk; ///< A chunk's render-rate samples at 2×.

	/// One lane type's scratch: a chunk's buffers at the render rate.
	template <class V>
	struct Scratch {
		using P = dsp::U32Of<V>;
		alignas(16) std::array<std::array<V, kRender>, 2> dry{};       ///< Each oscillator's dry render.
		alignas(16) std::array<std::array<P, kRender>, 2> dry_phase{}; ///< Each oscillator's dry phasor.
		alignas(16) std::array<std::array<V, kRender>, 2> own{};       ///< Each oscillator's own render.
		alignas(16) std::array<std::array<V, kRender>, 2> sine{};      ///< Each slot's ratio sine.
		alignas(16) std::array<V, kRender> noise{};                    ///< The noise.
		alignas(16) std::array<V, kRender> mix{};                      ///< The mix.
		alignas(16) std::array<P, kRender> phase{};                    ///< An oscillator's read phase.
		alignas(16) std::array<P, kRender> plain{}; ///< An oscillator's dry phasor, for its wet blend.
	};
	/// The widest lane type's scratch, which every lane type's fits in.
	using WidestScratch = Scratch<dsp::Pack<dsp::f32, 4>>;
	/// One buffer for every lane type's scratch: the audio tier renders one bank, and one chunk of it, at a time, so
	/// the widths never need theirs at once. An array of bytes creates the scratch object a lane type reads.
	alignas(WidestScratch) static inline constinit std::array<std::byte, sizeof(WidestScratch)> scratch_storage{};
	/// The scratch for lane type V, in scratch_storage.
	template <class V>
	[[nodiscard]] static Scratch<V>& scratch() {
		static_assert(sizeof(Scratch<V>) <= sizeof(WidestScratch) && alignof(Scratch<V>) <= alignof(WidestScratch));
		// NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast): implicit object creation in a byte array.
		return *std::launder(reinterpret_cast<Scratch<V>*>(scratch_storage.data()));
	}

	/// A sine read at @p phase: the saw set's last band is −(2/π)·sin.
	template <class V>
	[[nodiscard]] static V sine_at(dsp::U32Of<V> phase) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		constexpr std::size_t kSine = dsp::fp::kSawBands - 1;
		const dsp::U32Of<V> band{static_cast<uint32_t>(dsp::fp::band_offset(kSine))};
		const dsp::U32Of<V> bits{dsp::fp::band_bits(kSine)};
		return dsp::fp::read_band<V>(dsp::fp::saw_bands(), band, bits, phase) * V{-std::numbers::pi_v<dsp::f32> / 2.f};
	}

	/// Step 1: the dry renders the routing reads, the hard syncs' masters with them; marks the oscillators whose own
	/// render that already was.
	template <class V>
	static std::array<bool, 2> render_dry(const Shared& shared, const BlockT<V>& block, StateT<V>& state, Scratch<V>& s,
	                                      std::size_t m, warp::RampWindow window) {
		using P = dsp::U32Of<V>;
		std::array<bool, 2> rendered{};
		for (std::size_t k = 0; k < 2; ++k) {
			if (shared.own_is_dry[k]) {
				warp::render_osc(shared.osc[k], block.osc[k], state.osc[k], std::span<V>{s.dry[k]}.first(m),
				                 std::span<P>{s.dry_phase[k]}.first(m), warp::Inputs<V>{}, {}, window);
				rendered[k] = true;
			}
			else if (shared.dry_render[k]) {
				warp::render_osc(shared.dry[k], block.dry[k], state.dry[k], std::span<V>{s.dry[k]}.first(m),
				                 std::span<P>{s.dry_phase[k]}.first(m), warp::Inputs<V>{}, {}, window);
			}
		}
		return rendered;
	}

	/// Step 2: the noise, an LCG per lane, ±1.
	template <class V>
	static void render_noise(StateT<V>& state, Scratch<V>& s, std::size_t m) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		using P = dsp::U32Of<V>;
		for (std::size_t i = 0; i < m; ++i) {
			state.noise = (state.noise * P{1664525U}) + P{1013904223U};
			s.noise[i] = dsp::to_signed_unit(state.noise) * V{2.f};
		}
	}

	/// Step 3's inputs for oscillator @p k: each slot's signal (and a hard sync's master), its ratio sines rendered.
	template <class V>
	static warp::Inputs<V> inputs_for(std::size_t k, const Shared& shared, const BlockT<V>& block, StateT<V>& state,
	                                  Scratch<V>& s, std::size_t m) {
		using P = dsp::U32Of<V>;
		warp::Inputs<V> in;
		for (std::size_t sl = 0; sl < 2; ++sl) {
			switch (shared.modulator[k][sl]) {
			case Modulator::OtherOsc:
				in.signal[sl] = std::span<const V>{s.dry[1 - k]}.first(m);
				in.master[sl] = std::span<const P>{s.dry_phase[1 - k]}.first(m);
				break;
			case Modulator::Noise:
				in.signal[sl] = std::span<const V>{s.noise}.first(m);
				break;
			case Modulator::Sine:
				for (std::size_t i = 0; i < m; ++i) {
					state.sine_phase[k][sl] = state.sine_phase[k][sl] + block.sine_inc[k][sl];
					s.sine[sl][i] = sine_at<V>(state.sine_phase[k][sl]);
				}
				in.signal[sl] = std::span<const V>{s.sine[sl]}.first(m);
				break;
			case Modulator::Self:
				break;
			}
		}
		return in;
	}

	/// Step 4: the two oscillators' own renders and the noise, mixed at the render rate.
	template <class V>
	static void mix(const Shared& shared, const BlockT<V>& block, Scratch<V>& s, std::size_t m) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		const std::array<const V*, 2> own{shared.own_is_dry[0] ? s.dry[0].data() : s.own[0].data(),
		                                  shared.own_is_dry[1] ? s.dry[1].data() : s.own[1].data()};
		for (std::size_t i = 0; i < m; ++i) {
			V y = (own[0][i] * block.level1) + (own[1][i] * block.level2);
			if (shared.noise) {
				y = y + (s.noise[i] * block.noise_level);
			}
			s.mix[i] = y;
		}
	}

	/// One chunk: the steps of the file's description, then the decimator at 2×.
	template <class V>
	static void render_chunk(const Shared& shared, const BlockT<V>& block, StateT<V>& state, std::span<V> out,
	                         warp::RampWindow window) {
		using P = dsp::U32Of<V>;
		Scratch<V>& s = scratch<V>();
		const std::size_t m = out.size() * std::to_underlying(shared.rate);
		const std::array<bool, 2> rendered = render_dry(shared, block, state, s, m, window);
		if (shared.noise) {
			render_noise(state, s, m);
		}
		for (std::size_t k = 0; k < 2; ++k) {
			if (!rendered[k]) {
				warp::render_osc(shared.osc[k], block.osc[k], state.osc[k], std::span<V>{s.own[k]}.first(m),
				                 std::span<P>{s.phase}.first(m), inputs_for(k, shared, block, state, s, m),
				                 std::span<P>{s.plain}.first(m), window);
			}
		}
		mix(shared, block, s, m);
		if (shared.rate == warp::Rate::X2) {
			warp::decimate(state.decimator, std::span<const V>{s.mix}.first(m), out);
		}
		else {
			std::copy_n(s.mix.begin(), m, out.begin());
		}
	}
};

/// @brief The pool's Shared for @p sound: each oscillator's modes, its dry modes, the routing and the rate (2× for a
/// slot other than SUPER).
[[nodiscard]] inline WarpStage::Shared warp_shared_for(const WarpSound& sound) {
	WarpStage::Shared shared;
	// SUPER's copies are table reads at the pitch's own band, which alias no more than one read: 2x is for the other
	// warps.
	bool needs_2x = false;
	for (const WarpOscSound& osc : sound.osc) {
		for (const WarpSlotSound& slot : osc.slots) {
			const warp::Mode mode = detail::resolved_mode(osc, slot);
			needs_2x = needs_2x || (mode != warp::Mode::OFF && mode != warp::Mode::SUPER);
		}
	}
	shared.rate = needs_2x && !sound.dire ? warp::Rate::X2 : warp::Rate::X1;
	shared.noise = sound.noise;
	std::array<bool, 2> has_slots{};
	std::array<bool, 2> read_by_other{};
	for (std::size_t k = 0; k < 2; ++k) {
		warp::OscModes& modes = shared.osc[k];
		modes.shape = sound.osc[k].shape;
		modes.rate = shared.rate;
		modes.super_count = sound.osc[k].super_count;
		modes.table = sound.osc[k].table;
		for (std::size_t s = 0; s < 2; ++s) {
			const WarpSlotSound& slot = sound.osc[k].slots[s];
			const warp::Mode mode = detail::resolved_mode(sound.osc[k], slot);
			modes.slot[s] = mode;
			// A slot that reads no signal takes none: Self's input does no work (no sine rendered for it).
			shared.modulator[k][s] = detail::reads_signal(mode) ? slot.modulator : Modulator::Self;
			has_slots[k] = has_slots[k] || mode != warp::Mode::OFF;
			if (slot.modulator == Modulator::Self && mode == warp::Mode::FM_PHASE) {
				modes.feedback_slot = static_cast<int8_t>(s);
			}
			if (slot.modulator == Modulator::OtherOsc && detail::reads_signal(mode)) {
				read_by_other[1 - k] = true;
			}
			if (slot.modulator == Modulator::Noise && detail::reads_signal(mode)) {
				shared.noise = true;
			}
		}
		deluge::contract::audit(warp::modes_allowed(modes));
		shared.dry[k] = detail::without_slots(modes);
	}
	for (std::size_t k = 0; k < 2; ++k) {
		shared.own_is_dry[k] = read_by_other[k] && !has_slots[k];
		shared.dry_render[k] = read_by_other[k] && has_slots[k];
	}
	return shared;
}

/// @brief The warp voice: the warp source, an SVF, an envelope amplifier.
using WarpVoiceChain = std::tuple<WarpStage, SvfStage, AmpStage>;

/// @brief The warp row's voice: the warp source, the shaper slot, the filter/amp. On None and SvfAmp it renders as
/// WarpVoiceChain does, bit for bit.
using WarpToneChain = std::tuple<WarpStage, ShaperStage, FilterAmpStage>;

/// @brief One bank of the warp voice (a saw with FM phase from a triangle and a fold, through the SVF and amplifier),
/// cycles per sample on the A9 at n = 128: the `float_pool_warp` bench list (`fp_pool_warp_1`, 2 × `fp_pool_warp_2`,
/// 4 × `fp_pool_warp_4`), the SVF and amplifier fused after the warp stage, measured 2026-12-02 (every table here);
/// docs/dev/a9_dsp_performance.md, "The fused bank render".
inline constexpr CostTable kWarpVoiceCosts{.mono = 602.76f, .poly2 = 795.82f, .poly4 = 1018.40f};

/// @brief One bank of a SUPER sound alone (osc 1 a saw with seven copies, osc 2 a triangle, at 1×), cycles per sample
/// on the A9 at n = 128: `fp_pool_warp_super_{1,2,4}` in the `float_pool_warp` bench list, with the copy step inline
/// and one voice's copies in lanes beside a read warp.
inline constexpr CostTable kWarpSuperVoiceCosts{.mono = 504.29f, .poly2 = 894.52f, .poly4 = 1245.28f};
/// @brief One bank of a SUPER sound beside a warp (as kWarpSuperVoiceCosts, osc 1 with FM phase from osc 2 too, at
/// 2×): `fp_pool_warp_super_pm_{1,2,4}`.
inline constexpr CostTable kWarpSuperWarpedVoiceCosts{.mono = 1442.53f, .poly2 = 2467.70f, .poly4 = 3100.36f};

/// @brief One bank of a wavetable voice at its costliest recipe: osc 1 the WAVETABLE shape (64 frames) with FM linear
/// from osc 2 at wet 0.5 (a second, dry read each sample) and SCAN from osc 2 (the position moving every sample, so no
/// held-frame path), osc 2 a triangle, at 2×; cycles per sample on the A9 at n = 128: `fp_pool_warp_wt_{1,2,4}` in the
/// `float_pool_warp` bench list; docs/dev/a9_dsp_performance.md.
inline constexpr CostTable kWarpWavetableVoiceCosts{.mono = 989.23f, .poly2 = 1337.42f, .poly4 = 1811.36f};
/// @brief As kWarpWavetableVoiceCosts with osc 1 WAVETABLE_2D at 45° on a 256-frame table: `fp_pool_warp_wt2d_{1,2,4}`.
inline constexpr CostTable kWarpWavetable2dVoiceCosts{.mono = 1181.45f, .poly2 = 1956.12f, .poly4 = 3686.44f};
/// @brief Osc 1 WAVETABLE_2D (45°, 256 frames) with SUPER (seven copies) alone, at 1×: `fp_pool_warp_wt_super_{1,2,4}`.
/// Booked for SUPER on either wavetable shape in a 1× sound (SUPER's reads take no held path).
inline constexpr CostTable kWarpSuperWavetableVoiceCosts{.mono = 1605.46f, .poly2 = 2310.76f, .poly4 = 3550.88f};
/// @brief As kWarpSuperWavetableVoiceCosts with FM linear from osc 2 at wet 0.5 (each copy's dry read too), at 2×:
/// `fp_pool_warp_wt_super_warped_{1,2,4}`. Booked for SUPER on either wavetable shape in a 2× sound.
inline constexpr CostTable kWarpSuperWarpedWavetableVoiceCosts{.mono = 6051.46f, .poly2 = 8400.82f, .poly4 = 12236.84f};

} // namespace deluge::instruments::modern::audio::pool

namespace deluge::instruments::modern::audio::pool::detail {
/// The table an oscillator on a wavetable shape books: SUPER's (at the sound's rate: @p warped is a 2× sound) if it
/// has SUPER, else its shape's.
[[nodiscard]] constexpr const CostTable& wavetable_cost(const WarpOscSound& osc, bool warped) {
	for (const WarpSlotSound& slot : osc.slots) {
		if (resolved_mode(osc, slot) == warp::Mode::SUPER) {
			return warped ? kWarpSuperWarpedWavetableVoiceCosts : kWarpSuperWavetableVoiceCosts;
		}
	}
	return osc.shape == warp::Shape::WAVETABLE_2D ? kWarpWavetable2dVoiceCosts : kWarpWavetableVoiceCosts;
}
} // namespace deluge::instruments::modern::audio::pool::detail

export namespace deluge::instruments::modern::audio::pool {

/// @brief The bank costs a pool for @p sound is built with. Each class the sound holds is a whole measured voice: SUPER
/// on a VA shape (SUPER beside a warp at 2×, or alone), and each oscillator on a wavetable shape
/// (detail::wavetable_cost). One class books its table; several book their sum, since two oscillators each costing
/// a class cost about both (the sum books the shared filter, amplifier and other oscillator once more than they run, so
/// the pool culls a little early, never late). A sound of no class books the plain voice.
/// @details A SUPER sound is booked at seven copies whatever its count, and each wavetable class at its costliest
/// recipe: a dry read beside a moving position, and the 2D shape's at 45° and 256 frames.
[[nodiscard]] constexpr CostTable warp_costs_for(const WarpSound& sound) {
	bool va_super = false;
	bool warped = false;
	for (const WarpOscSound& osc : sound.osc) {
		const bool table_shape = osc.shape == warp::Shape::WAVETABLE || osc.shape == warp::Shape::WAVETABLE_2D;
		for (const WarpSlotSound& slot : osc.slots) {
			const warp::Mode mode = detail::resolved_mode(osc, slot);
			va_super = va_super || (mode == warp::Mode::SUPER && !table_shape);
			warped = warped || (mode != warp::Mode::OFF && mode != warp::Mode::SUPER);
		}
	}
	CostTable cost{};
	bool any = false;
	if (va_super) {
		cost = warped ? kWarpSuperWarpedVoiceCosts : kWarpSuperVoiceCosts;
		any = true;
	}
	for (const WarpOscSound& osc : sound.osc) {
		if (osc.shape == warp::Shape::WAVETABLE || osc.shape == warp::Shape::WAVETABLE_2D) {
			cost = cost + detail::wavetable_cost(osc, warped);
			any = true;
		}
	}
	return any ? cost : kWarpVoiceCosts;
}

} // namespace deluge::instruments::modern::audio::pool
