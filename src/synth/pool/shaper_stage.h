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
#include "dsp/core/mode.h"
#include "dsp/core/pack_f32.h"
#include "dsp/core/poly_kernel.h"
#include "dsp/core/sample.h"
#include "dsp/core/sample_lanes.h"
#include "dsp/float/math/param_ramp.h"
#include "dsp/float/osc/u32_pack.h"
#include "dsp/float/shaping/bit_crush.h"
#include "dsp/float/shaping/clip_drive.h"
#include "dsp/float/shaping/folder.h"
#include "dsp/float/shaping/table_shaper.h"
#include "synth/pool/blep_voice.h"
#include "synth/pool/stage.h"

#include <array>
#include <cassert>
#include <cmath>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <span>
#include <tuple>

/// @file
/// @brief ShaperStage: a voice's shaper slot as a pool stage, one of the Macro shaping kernels or none.
namespace deluge::synth::fp {

/// @brief What a sound's shaper slot runs.
enum class ShaperKind : uint8_t {
	None,      ///< The signal as it is.
	Fold,      ///< fp::Folder FOLD: MI's sine fold into an arctangent.
	Fold2,     ///< fp::Folder FOLD_2: MI's five-stage diode folder.
	Parabolic, ///< fp::Folder PARABOLIC: the layered drum's parabolic fold.
	Table,     ///< fp::TableShaper: MI's waveshaper morph.
	Crush,     ///< fp::BitCrush: a quantiser to a whole number of levels.
	Drive,     ///< fp::ClipDrive: the layered drum's hard-clipped drive.
};
/// The kinds a stage's block loop is made for.
using ShaperKinds = dsp::ModeList<ShaperKind::None, ShaperKind::Fold, ShaperKind::Fold2, ShaperKind::Parabolic,
                                  ShaperKind::Table, ShaperKind::Crush, ShaperKind::Drive>;

/// @brief How a bank lays out its parts for the shaper: a part per lane (voice lanes), or each part's consecutive
/// samples in the lanes, one part after another (sample lanes). Either is bit for bit the same part.
enum class LaneLayout : uint8_t {
	Auto,        ///< As kShaperSampleLaned says for the kind and the bank's width: production's.
	VoiceLanes,  ///< A part per lane, a sample at a time (benches and specs force it).
	SampleLanes, ///< Each part's samples four to a step (benches and specs force it).
};

/// @brief Whether the shaper renders each width as sample lanes, by ShaperKind, then width (Mono, Poly2, Poly4): the
/// cheaper layout as the rig measured it cold (`sample_lanes` bench list, tools/sample_lanes_breakover.py choice;
/// 2026-12-11): sample lanes at Mono and Poly2 for every kind, voice lanes at Poly4. Warm runs agree at every width.
inline constexpr std::array<std::array<bool, 3>, 7> kShaperSampleLaned{{
    {false, false, false}, // None: nothing to step
    {true, true, false},   // Fold
    {true, true, false},   // Fold2
    {true, true, false},   // Parabolic
    {true, true, false},   // Table
    {true, true, false},   // Crush
    {true, true, false},   // Drive
}};

/// @brief Whether kind @p kind under @p layout renders a bank of @p lanes parts (1, 2 or 4) as sample lanes.
[[nodiscard]] constexpr bool sample_laned(ShaperKind kind, LaneLayout layout, std::size_t lanes) {
	switch (layout) {
	case LaneLayout::VoiceLanes:
		return false;
	case LaneLayout::SampleLanes:
		return true;
	case LaneLayout::Auto:
		break;
	}
	const auto& widths = kShaperSampleLaned[static_cast<std::size_t>(kind)];
	if (lanes == 1) {
		return widths[0];
	}
	return lanes == 2 ? widths[1] : widths[2];
}

/// @brief One shaping kernel, its kind per sound and its amount per block, blended into the dry signal by the amount:
/// `x + wet·(shaped − x)`, so amount 0 is the input exactly (from note-on and after a sweep back to 0; a −0.0 sample
/// comes out as +0.0) and amount 1 the kernel at full depth, fully wet.
/// @details The amount (clamped to [0, 1], NaN taking 0) sets both: wet rises to 1 by amount 0.25, and the depth runs
/// over the kernel's range, Folder's gain (Fold, Fold2) or amount (Parabolic) to 0.5, TableShaper's shape and
/// ClipDrive's drive to 1, BitCrush's levels from 2^24 − 1 down to 6 on a log scale. Each kernel ramps its own
/// targets per sample, and the wet ramps beside them. The input is not normalised: Fold, Fold2, Table and Parabolic
/// hold it to ±1 (Parabolic by the stage: its kernel's ±2 would fold a loud input back far past full scale), Crush to
/// ±2, Drive to ±4, so a louder source clips into the shaper.
struct ShaperStage {
	using Folder = dsp::fp::Folder;
	using Table = dsp::fp::TableShaper;
	using Crush = dsp::fp::BitCrush;
	using Drive = dsp::fp::ClipDrive;

	/// @brief The sound's kind.
	struct Shared {
		ShaperKind kind = ShaperKind::None;   ///< What every part's slot runs.
		LaneLayout layout = LaneLayout::Auto; ///< Auto in production; benches and specs force either layout.
		bool operator==(const Shared&) const = default;
	};
	template <class V>
	using CoefficientsT = NoCoefficients<V>;
	/// @brief The amount, per block.
	template <class V>
	struct BlockT {
		V amount{}; ///< 0 to 1, clamped by the stage.
		// NOLINTNEXTLINE(readability-identifier-naming): `fields` is the name set_lane requires.
		static constexpr auto fields = std::tuple{&BlockT::amount};
	};
	/// @brief Every kernel's ramps and the wet's: only the kind's are stepped.
	template <class V>
	struct StateT {
		Folder::StateT<V> folder{}; ///< Fold, Fold2 and Parabolic.
		Table::StateT<V> table{};   ///< Table.
		Crush::StateT<V> crush{};   ///< Crush.
		Drive::StateT<V> drive{};   ///< Drive.
		V wet{};                    ///< The blend, ramping.
		// NOLINTNEXTLINE(readability-identifier-naming): `fields` is the name set_lane requires.
		static constexpr auto fields =
		    std::tuple{&StateT::folder, &StateT::table, &StateT::crush, &StateT::drive, &StateT::wet};
	};
	/// @brief One part's block for @p amount.
	[[nodiscard]] static BlockT<dsp::f32> block(dsp::f32 amount) { return {.amount = amount}; }
	/// @brief A bank's block for @p amount, a lane per part.
	template <class V>
	[[nodiscard]] static BlockT<V> block(V amount) {
		return {.amount = amount};
	}

	[[nodiscard]] static CoefficientsT<dsp::f32> coefficients(const Shared& /*shared*/, const NoteOn& /*on*/) {
		return {};
	}
	/// @brief A part starts with every ramp at 0.
	[[nodiscard]] static StateT<dsp::f32> start(const Shared& /*shared*/, const NoteOn& /*on*/) { return {}; }

	/// @brief @p io shaped in place, a whole block: the stage has no per-sample form, so a pool renders it before its
	/// fused tail and compiles that tail for the stages after it alone. None leaves @p io as it is.
	/// The layout is sample_laned's for the kind and the bank's width: as sample lanes, each part renders four
	/// consecutive samples a step through dsp::sample_render (a Poly bank's parts one after another, through columns);
	/// as voice lanes, a sample at a time. Either is bit for bit the per-sample form.
	template <class V>
	static void render_block(const Shared& shared, const CoefficientsT<V>& coefficients, const BlockT<V>& block,
	                         StateT<V>& state, std::span<V> io) {
		constexpr std::size_t kN = dsp::fp::kLanesOf<V>;
		if (shared.kind == ShaperKind::None) {
			return;
		}
		// A Poly bank's block longer than the columns hold (no pool block is today) takes the per-sample form: the same
		// bits.
		const bool fits = kN == 1 || io.size() <= kColumn;
		if (!sample_laned(shared.kind, shared.layout, kN) || !fits) {
			render_per_sample(shared, coefficients, block, state, io);
		}
		else if constexpr (kN == 1) {
			render_sample_lanes(shared, coefficients, block, state, io);
		}
		else {
			render_columns(shared, block, state, io);
		}
	}

	/// @brief @p io shaped in place a sample at a time: the reference form every layout matches bit for bit.
	template <class V>
	static void render_per_sample(const Shared& shared, const CoefficientsT<V>& coefficients, const BlockT<V>& block,
	                              StateT<V>& state, std::span<V> io) {
		if (shared.kind == ShaperKind::None) {
			return;
		}
		const StepT<V> prepared = begin(shared, coefficients, block, state, io.size());
		with_stepper(shared, [&]<class St>(const St& /*stepper*/) {
			for (V& y : io) {
				y = St::template step<V>(coefficients, block, prepared, state, y);
			}
		});
	}

private:
	/// @brief The block's ramp steps: the kind's kernel's and the wet's.
	template <class V>
	struct StepT {
		Folder::BlockT<V> folder{}; ///< Its ramps' steps.
		Table::BlockT<V> table{};   ///< Its ramp's step.
		Crush::BlockT<V> crush{};   ///< Its ramp's step.
		Drive::BlockT<V> drive{};   ///< Its ramp's step.
		V wet{};                    ///< The wet's step.
	};

	/// @brief The kind's kernel's ramp steps and the wet's, to this block's amount over @p n samples.
	template <class V>
	[[nodiscard]] static StepT<V> begin(const Shared& shared, const CoefficientsT<V>& /*coefficients*/,
	                                    const BlockT<V>& block, StateT<V>& state, std::size_t n) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		const V a = dsp::clamp_lanes(dsp::or_if_nan(block.amount, 0.F), 0.F, 1.F);
		StepT<V> step{};
		step.wet = dsp::fp::ramp_step(dsp::clamp_lanes(a * V{4.F}, 0.F, 1.F), state.wet, dsp::fp::ramp_inverse(n));
		switch (shared.kind) {
		case ShaperKind::Fold:
		case ShaperKind::Fold2:
		case ShaperKind::Parabolic: {
			const V depth = a * V{0.5F};
			step.folder = Folder::prepare(Folder::CoefficientsT<V>{.gain = depth, .amount = depth}, state.folder, n);
			break;
		}
		case ShaperKind::Table:
			step.table = Table::prepare(Table::CoefficientsT<V>{.shape = a}, state.table, n);
			break;
		case ShaperKind::Crush:
			step.crush = Crush::prepare(Crush::CoefficientsT<V>{.levels = crush_levels(a)}, state.crush, n);
			break;
		case ShaperKind::Drive:
			step.drive = Drive::prepare(Drive::CoefficientsT<V>{.drive = a}, state.drive, n);
			break;
		case ShaperKind::None:
			break;
		}
		return step;
	}
	/// @brief One sample through kind @p K, blended by the wet.
	template <ShaperKind K>
	struct Stepper {
		template <class V>
		[[nodiscard, gnu::always_inline]] static V step(const CoefficientsT<V>& /*coefficients*/,
		                                                const BlockT<V>& /*block*/, const StepT<V>& prepared,
		                                                StateT<V>& state, V x) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
			if constexpr (K == ShaperKind::None) {
				return x;
			}
			else {
				const V shaped = shape(prepared, state, x);
				const V wet = dsp::fp::ramp_next(state.wet, prepared.wet);
				return x + (wet * (shaped - x));
			}
		}

	private:
		template <class V>
		[[nodiscard, gnu::always_inline]] static V shape(const StepT<V>& prepared, StateT<V>& state, V x) {
			const Folder::CoefficientsT<V> folder_c{}; // the folds read their ramps, not their coefficients
			if constexpr (K == ShaperKind::Fold) {
				return Folder::template step<Folder::Mode::FOLD, V>(folder_c, prepared.folder, state.folder, x);
			}
			else if constexpr (K == ShaperKind::Fold2) {
				return Folder::template step<Folder::Mode::FOLD_2, V>(folder_c, prepared.folder, state.folder, x);
			}
			else if constexpr (K == ShaperKind::Parabolic) {
				// Its own ±2 hold lets an input past ±1 fold back to about 18× full scale at depth 0.5; the layered
				// drum it comes from never feeds it past ±1, where it peaks under 0.85, so the slot holds it there.
				const V held = dsp::clamp_lanes(x, -1.F, 1.F);
				return Folder::template step<Folder::Mode::PARABOLIC, V>(folder_c, prepared.folder, state.folder, held);
			}
			else if constexpr (K == ShaperKind::Table) {
				return Table::template step<V>(Table::CoefficientsT<V>{}, prepared.table, state.table, x);
			}
			else if constexpr (K == ShaperKind::Crush) {
				return Crush::template step<V>(Crush::CoefficientsT<V>{}, prepared.crush, state.crush, x);
			}
			else {
				return Drive::template step<V>(Drive::CoefficientsT<V>{}, prepared.drive, state.drive, x);
			}
		}
	};
	/// @brief Calls @p f with the stepper of the sound's kind.
	template <class F>
	[[gnu::always_inline]] static void with_stepper(const Shared& shared, const F& f) {
		dsp::with_mode<ShaperKinds>(
		    shared.kind,
		    // NOLINTNEXTLINE(readability-redundant-lambda-parameter-list): the attribute needs the list
		    [&]<ShaperKind K>() __attribute__((always_inline)) { f(Stepper<K>{}); });
	}
	/// @brief BitCrush's levels for amount @p a in [0, 1]: 2^24 − 1 at 0, 6 at 1, log-linear between.
	template <class V>
	[[nodiscard]] static V crush_levels(V a) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		constexpr dsp::f32 kFewest = 6.F;
		const dsp::f32 span = std::log2(Crush::kMost / kFewest);
		V levels{};
		for (std::size_t l = 0; l < dsp::fp::kLanesOf<V>; ++l) {
			const dsp::f32 x = dsp::fp::lane_of(a, l);
			dsp::fp::put_lane(levels, l, kFewest * std::exp2(span * (1.F - x)));
		}
		return levels;
	}

	using P4 = dsp::Pack<dsp::f32, 4>;

	/// @brief Kind @p K's step and advance over one part's state and its form over packs, for dsp::sample_render:
	/// the kernel's ramps, then the wet's, as Stepper<K> moves them.
	template <ShaperKind K>
	struct SampleStepper {
		using State = StateT<dsp::f32>;
		template <class W>
		using StateOver = StateT<W>;

		const StepT<dsp::f32>* prepared; ///< The block's ramp steps.
		const StepT<P4>* packed;         ///< The same in every lane.

		[[nodiscard, gnu::always_inline]] dsp::f32 step(State& s, dsp::f32 x) const {
			return Stepper<K>::template step<dsp::f32>({}, {}, *prepared, s, x);
		}
		[[nodiscard, gnu::always_inline]] P4 step(StateOver<P4>& s, P4 x) const {
			return Stepper<K>::template step<P4>({}, {}, *packed, s, x);
		}
		[[gnu::always_inline]] void advance(State& s) const { advance_over(*prepared, s); }
		[[gnu::always_inline]] void advance(StateOver<P4>& s) const { advance_over(*packed, s); }

	private:
		template <class V>
		[[gnu::always_inline]] static void advance_over(const StepT<V>& p, StateT<V>& s) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
			if constexpr (K == ShaperKind::None) {
				return;
			}
			else {
				if constexpr (K == ShaperKind::Fold || K == ShaperKind::Fold2 || K == ShaperKind::Parabolic) {
					Folder::advance(p.folder, s.folder);
				}
				else if constexpr (K == ShaperKind::Table) {
					Table::advance(p.table, s.table);
				}
				else if constexpr (K == ShaperKind::Crush) {
					Crush::advance(p.crush, s.crush);
				}
				else {
					Drive::advance(p.drive, s.drive);
				}
				static_cast<void>(dsp::fp::ramp_next(s.wet, p.wet));
			}
		}
	};

	/// The longest block a bank renders through columns (a pool's kMaxBlock).
	static constexpr std::size_t kColumn = 128;

	/// @brief A Poly bank's block as sample lanes: each lane's samples out to a column (a transpose of each group of
	/// kN), each part rendered alone from its state and block taken out of the bank, then back (ResonatorStage's
	/// pattern). The columns are 2 KB of stack at most.
	template <class V>
	static void render_columns(const Shared& shared, const BlockT<V>& block, StateT<V>& state, std::span<V> io) {
		constexpr std::size_t kN = dsp::fp::kLanesOf<V>;
		const std::size_t n = io.size();
		assert(n <= kColumn);
		std::array<dsp::f32, kN * kColumn> columns; // every sample written before it is read
		const auto column = [&](std::size_t l) { return columns.data() + (l * kColumn); };
		std::size_t i = 0;
		for (; i + kN <= n; i += kN) {
			std::array<V, kN> m;
			for (std::size_t t = 0; t < kN; ++t) {
				m[t] = io[i + t];
			}
			dsp::transpose(m); // m[l] = lane l's samples i … i + kN − 1
			for (std::size_t l = 0; l < kN; ++l) {
				m[l].store(column(l) + i);
			}
		}
		for (; i < n; ++i) {
			for (std::size_t l = 0; l < kN; ++l) {
				column(l)[i] = io[i].get(l);
			}
		}
		for (std::size_t l = 0; l < kN; ++l) {
			auto part = dsp::get_lane<StateT<dsp::f32>>(state, l);
			const auto part_block = dsp::get_lane<BlockT<dsp::f32>>(block, l);
			render_sample_lanes(shared, CoefficientsT<dsp::f32>{}, part_block, part, std::span{column(l), n});
			dsp::set_lane(state, l, part);
		}
		i = 0;
		for (; i + kN <= n; i += kN) {
			std::array<V, kN> m;
			for (std::size_t l = 0; l < kN; ++l) {
				m[l] = V::load(column(l) + i);
			}
			dsp::transpose(m); // m[t] = sample i + t's lanes
			for (std::size_t t = 0; t < kN; ++t) {
				io[i + t] = m[t];
			}
		}
		for (; i < n; ++i) {
			for (std::size_t l = 0; l < kN; ++l) {
				io[i].set(l, column(l)[i]);
			}
		}
	}

	/// @brief @p s's every step in every lane of a pack.
	[[nodiscard]] static StepT<P4> broadcast(const StepT<dsp::f32>& s) {
		return {.folder = {.gain = P4{s.folder.gain}, .amount = P4{s.folder.amount}},
		        .table = {.shape = P4{s.table.shape}},
		        .crush = {.levels = P4{s.crush.levels}},
		        .drive = {.drive = P4{s.drive.drive}},
		        .wet = P4{s.wet}};
	}

	/// @brief One part's block as sample lanes: begin over f32, its steps broadcast to every lane (bit for bit the
	/// scalar steps, with none of begin's work again), then one dsp::sample_render. A block shorter than a pack only
	/// runs the scalar tail, so it builds no packed steps.
	static void render_sample_lanes(const Shared& shared, const CoefficientsT<dsp::f32>& coefficients,
	                                const BlockT<dsp::f32>& block, StateT<dsp::f32>& state, std::span<dsp::f32> io) {
		const StepT<dsp::f32> prepared = begin(shared, coefficients, block, state, io.size());
		const StepT<P4> packed = io.size() >= 4 ? broadcast(prepared) : StepT<P4>{};
		// NOLINTNEXTLINE(readability-redundant-lambda-parameter-list): the attribute needs the list
		dsp::with_mode<ShaperKinds>(shared.kind, [&]<ShaperKind K>() __attribute__((always_inline)) {
			dsp::sample_render<4>(SampleStepper<K>{.prepared = &prepared, .packed = &packed}, state, io, io.data());
		});
	}
};

static_assert(pool_stage<ShaperStage> && !steppable_stage<ShaperStage>);

} // namespace deluge::synth::fp
