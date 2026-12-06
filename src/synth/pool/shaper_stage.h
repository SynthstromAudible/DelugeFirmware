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
#include "dsp/core/sample.h"
#include "dsp/float/math/param_ramp.h"
#include "dsp/float/osc/u32_pack.h"
#include "dsp/float/shaping/bit_crush.h"
#include "dsp/float/shaping/clip_drive.h"
#include "dsp/float/shaping/folder.h"
#include "dsp/float/shaping/table_shaper.h"
#include "synth/pool/blep_voice.h"
#include "synth/pool/stage.h"

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <span>
#include <tuple>

/// @file
/// @brief ShaperStage: a voice's shaper slot as a pool stage, one of the Macro shaping kernels or none.
namespace deluge::synth::fp {

/// @brief What a sound's shaper slot runs.
enum class ShaperKind : uint8_t {
	NONE,      ///< The signal as it is.
	FOLD,      ///< fp::Folder FOLD: MI's sine fold into an arctangent.
	FOLD_2,    ///< fp::Folder FOLD_2: MI's five-stage diode folder.
	PARABOLIC, ///< fp::Folder PARABOLIC: the layered drum's parabolic fold.
	TABLE,     ///< fp::TableShaper: MI's waveshaper morph.
	CRUSH,     ///< fp::BitCrush: a quantiser to a whole number of levels.
	DRIVE,     ///< fp::ClipDrive: the layered drum's hard-clipped drive.
};
/// The kinds a stage's step is made for.
using ShaperKinds = dsp::ModeList<ShaperKind::NONE, ShaperKind::FOLD, ShaperKind::FOLD_2, ShaperKind::PARABOLIC,
                                  ShaperKind::TABLE, ShaperKind::CRUSH, ShaperKind::DRIVE>;

/// @brief One shaping kernel, its kind per sound and its amount per block, blended into the dry signal by the amount:
/// `x + wet·(shaped − x)`, so amount 0 is the input exactly and amount 1 the kernel at full depth, fully wet.
/// @details The amount (clamped to [0, 1], NaN taking 0) sets both: wet rises to 1 by amount 0.25, and the depth runs
/// over the kernel's range, Folder's gain (FOLD, FOLD_2) or amount (PARABOLIC) to 0.5, TableShaper's shape and
/// ClipDrive's drive to 1, BitCrush's levels from 2^24 − 1 down to 6 on a log scale. Each kernel ramps its own
/// targets per sample, and the wet ramps beside them. The input is not normalised: FOLD, FOLD_2, TABLE and PARABOLIC
/// hold it to ±1 (PARABOLIC by the stage: its kernel's ±2 would fold a loud input back far past full scale), CRUSH to
/// ±2, DRIVE to ±4, so a louder source clips into the shaper.
struct ShaperStage {
	using Folder = dsp::fp::Folder;
	using Table = dsp::fp::TableShaper;
	using Crush = dsp::fp::BitCrush;
	using Drive = dsp::fp::ClipDrive;

	/// @brief The sound's kind.
	struct Shared {
		ShaperKind kind = ShaperKind::NONE; ///< What every part's slot runs.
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
		Folder::StateT<V> folder{}; ///< FOLD, FOLD_2 and PARABOLIC.
		Table::StateT<V> table{};   ///< TABLE.
		Crush::StateT<V> crush{};   ///< CRUSH.
		Drive::StateT<V> drive{};   ///< DRIVE.
		V wet{};                    ///< The blend, ramping.
		// NOLINTNEXTLINE(readability-identifier-naming): `fields` is the name set_lane requires.
		static constexpr auto fields =
		    std::tuple{&StateT::folder, &StateT::table, &StateT::crush, &StateT::drive, &StateT::wet};
	};
	/// @brief The block's ramp steps: the kind's kernel's and the wet's.
	template <class V>
	struct StepT {
		Folder::BlockT<V> folder{}; ///< Its ramps' steps.
		Table::BlockT<V> table{};   ///< Its ramp's step.
		Crush::BlockT<V> crush{};   ///< Its ramp's step.
		Drive::BlockT<V> drive{};   ///< Its ramp's step.
		V wet{};                    ///< The wet's step.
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

	/// @brief The kind's kernel's ramp steps and the wet's, to this block's amount over @p n samples.
	template <class V>
	[[nodiscard]] static StepT<V> begin(const Shared& shared, const CoefficientsT<V>& /*coefficients*/,
	                                    const BlockT<V>& block, StateT<V>& state, std::size_t n) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		const V a = dsp::clamp_lanes(dsp::or_if_nan(block.amount, 0.F), 0.F, 1.F);
		StepT<V> step{};
		step.wet = dsp::fp::ramp_step(dsp::clamp_lanes(a * V{4.F}, 0.F, 1.F), state.wet, dsp::fp::ramp_inverse(n));
		switch (shared.kind) {
		case ShaperKind::FOLD:
		case ShaperKind::FOLD_2:
		case ShaperKind::PARABOLIC: {
			const V depth = a * V{0.5F};
			step.folder = Folder::prepare(Folder::CoefficientsT<V>{.gain = depth, .amount = depth}, state.folder, n);
			break;
		}
		case ShaperKind::TABLE:
			step.table = Table::prepare(Table::CoefficientsT<V>{.shape = a}, state.table, n);
			break;
		case ShaperKind::CRUSH:
			step.crush = Crush::prepare(Crush::CoefficientsT<V>{.levels = crush_levels(a)}, state.crush, n);
			break;
		case ShaperKind::DRIVE:
			step.drive = Drive::prepare(Drive::CoefficientsT<V>{.drive = a}, state.drive, n);
			break;
		case ShaperKind::NONE:
			break;
		}
		return step;
	}
	/// @brief No runs: the whole block.
	template <class V>
	[[nodiscard]] static std::size_t run_length(const Shared& /*shared*/, const CoefficientsT<V>& /*coefficients*/,
	                                            const StateT<V>& /*state*/, std::size_t n) {
		return n;
	}
	/// @brief Nothing to enter: one run.
	template <class V>
	static void prepare_run(const Shared& /*shared*/, const CoefficientsT<V>& /*coefficients*/, StateT<V>& /*state*/,
	                        std::size_t /*m*/) {}

	/// @brief One sample through kind @p K, blended by the wet.
	template <ShaperKind K>
	struct Stepper {
		template <class V>
		[[nodiscard, gnu::always_inline]] static V step(const CoefficientsT<V>& /*coefficients*/,
		                                                const BlockT<V>& /*block*/, const StepT<V>& prepared,
		                                                StateT<V>& state, V x) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
			if constexpr (K == ShaperKind::NONE) {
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
			if constexpr (K == ShaperKind::FOLD) {
				return Folder::template step<Folder::Mode::FOLD, V>(folder_c, prepared.folder, state.folder, x);
			}
			else if constexpr (K == ShaperKind::FOLD_2) {
				return Folder::template step<Folder::Mode::FOLD_2, V>(folder_c, prepared.folder, state.folder, x);
			}
			else if constexpr (K == ShaperKind::PARABOLIC) {
				// Its own ±2 hold lets an input past ±1 fold back to about 18× full scale at depth 0.5; the layered
				// drum it comes from never feeds it past ±1, where it peaks under 0.85, so the slot holds it there.
				const V held = dsp::clamp_lanes(x, -1.F, 1.F);
				return Folder::template step<Folder::Mode::PARABOLIC, V>(folder_c, prepared.folder, state.folder, held);
			}
			else if constexpr (K == ShaperKind::TABLE) {
				return Table::template step<V>(Table::CoefficientsT<V>{}, prepared.table, state.table, x);
			}
			else if constexpr (K == ShaperKind::CRUSH) {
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
	/// @brief @p io shaped in place.
	template <class V>
	static void render_block(const Shared& shared, const CoefficientsT<V>& coefficients, const BlockT<V>& block,
	                         StateT<V>& state, std::span<V> io) {
		const StepT<V> prepared = begin(shared, coefficients, block, state, io.size());
		with_stepper(shared, [&]<class St>(const St& /*stepper*/) {
			for (V& y : io) {
				y = St::template step<V>(coefficients, block, prepared, state, y);
			}
		});
	}

private:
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
};

static_assert(steppable_stage<ShaperStage>);

} // namespace deluge::synth::fp
