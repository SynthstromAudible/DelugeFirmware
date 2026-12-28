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

module;

#include "plugin/types/engine_view.h"
#include "plugin/types/float_param.h"
#include "plugin/types/param.h"
#include "plugin/types/resource.h"

/// @file
/// @brief The Wavetable FM engine as a modern engine row: six wavetable operators and their grid (the Wavetable FM
/// source), an SVF and an envelope amplifier (the program the instrument hands it).
export module deluge.instruments.modern.audio.rows:wfm;

import std.compat;
import deluge.dsp.core;
import deluge.dsp.fp.envelope;
import deluge.dsp.fp.wavetable;
import deluge.instruments.modern.audio.pool;
import :contract;

export namespace deluge::instruments::modern::audio::rows {

/// @brief An operator's params, in its block of kWfmOpParams.
enum class WfmOpParam : uint32_t {
	Coarse,   ///< Ratio to the note, 0.5 to 32, snapped to 0.5, 1, 2, 3 … 32.
	Fine,     ///< Semitones on the ratio, −1 to 1.
	FixedHz,  ///< A fixed operator's pitch, 1 Hz to 10 kHz.
	Detune,   ///< Cents, −50 to 50 (ratio or fixed).
	Position, ///< Frame position, 0 to 1.
	Output,   ///< Output level, 0 to 1.
	Mod,      ///< Mod amount, 0 to 1.
	Attack,   ///< Envelope times in seconds, sustain a level.
	Decay,
	Sustain,
	Release,
};
inline constexpr uint32_t kWfmOpParams = static_cast<uint32_t>(WfmOpParam::Release) + 1; ///< An operator's params.
inline constexpr uint32_t kWfmPhaseDepthBase = 66;     ///< Phase depths: + 6·from + to, 0 to 1.
inline constexpr uint32_t kWfmPositionDepthBase = 102; ///< Position depths: + 6·from + to, −1 to 1.
inline constexpr uint32_t kWfmCutoff = 138;            ///< The SVF's cutoff, Hz, 20 to 20000.
inline constexpr uint32_t kWfmResonance = 139;         ///< The SVF's Q, 0.5 to 40.
inline constexpr uint32_t kWfmShaperAmount = 140;      ///< The shaper slot's amount, 0 to 1.
inline constexpr uint32_t kWfmLpgLevel = 141;          ///< The LPG's level, 0 to 1.
inline constexpr uint32_t kWfmLpgColour = 142;         ///< The LPG's colour, 0 to 1.
inline constexpr uint32_t kWfmLpgDecay = 143;          ///< The LPG's decay, 0 to 1.
inline constexpr uint32_t kWfmParamCount = 144;        ///< The row's params: kMaxRowParams exactly.
static_assert(kWfmPhaseDepthBase == pool::kWfmOps * kWfmOpParams);

/// @return Operator @p op 's param @p p 's id.
[[nodiscard]] constexpr uint32_t wfm_op_param(std::size_t op, WfmOpParam p) {
	return (static_cast<uint32_t>(op) * kWfmOpParams) + static_cast<uint32_t>(p);
}

namespace detail {
/// @return The ratio a coarse value snaps to: 0.5, then 1 to 32 (NaN reads 1).
[[nodiscard]] float snapped_ratio(float coarse);
/// @brief The Wavetable FM controls of each lane of V from the row's @p values (by id, a lane per part) and each lane's
/// note in @p parts, under @p shared (which operators are pitched in Hz).
template <class V>
[[nodiscard]] pool::WfmPartControlsT<V> wfm_controls(const pool::WfmStage::Shared& shared, std::span<const V> values,
                                                     std::span<const PartInput, dsp::kLanesOf<V>> parts,
                                                     const RowContext& context);
} // namespace detail

/// @brief The Wavetable FM engine row.
struct WfmRow {
	static constexpr std::string_view kName = "wfm";                              ///< The engine's name in files.
	static constexpr plugin::EngineKind kViewKind = plugin::EngineKind::FloatWfm; ///< What its engine view reads as.
	using Sound = pool::WfmSound;
	using Chain = pool::WfmToneChain;
	using Shared = std::tuple<pool::WfmStage::Shared, pool::ShaperStage::Shared, pool::FilterAmpStage::Shared>;
	using Settings = std::tuple<pool::NoSettings, pool::NoSettings, pool::FilterAmpStage::SettingsT>;
	template <class V>
	using BlocksT =
	    std::tuple<pool::WfmStage::BlockT<V>, pool::ShaperStage::BlockT<V>, pool::FilterAmpStage::BlockT<V>>;
	using Blocks = BlocksT<dsp::f32>;

	/// @brief Builds the saw bands the SINE operators read and the shaper's curves (once; off the audio tier).
	static void prepare();
	/// @return The row's params, ids 0 to kWfmParamCount − 1.
	[[nodiscard]] static std::span<const plugin::FloatParam> params();
	/// @return The pool's Shared for @p sound: its topology, waves, tables and rate.
	[[nodiscard]] static Shared shared_for(const Sound& sound, std::span<const float> values,
	                                       const RowContext& context);
	/// @return The pool's settings: @p amp, the amp envelope's program.
	[[nodiscard]] static Settings settings_for(const Sound& sound, const dsp::fp::Program& amp,
	                                           const RowContext& context);
	/// @return No line per voice: the engine keeps none.
	[[nodiscard]] static constexpr std::size_t line_bytes(const Sound& /*sound*/) { return 0; }
	/// @return The bank costs a pool for @p sound books.
	[[nodiscard]] static pool::CostTable costs_for(const Sound& sound);
	/// @brief A bank's block controls, lane l from the row's @p values (by id, as V) and the note of `parts[l]`.
	template <class V>
	static void controls(const Shared& shared, std::span<const V> values,
	                     std::span<const PartInput, dsp::kLanesOf<V>> parts, const RowContext& context,
	                     BlocksT<V>& blocks);
	/// @return Whether operator @p k of @p sound reads a user wavetable: one that is on and a Wavetable.
	[[nodiscard]] static constexpr bool reads_table(const Sound& sound, std::size_t k) {
		return k < sound.ops.size() && sound.ops[k].on && sound.ops[k].shape == pool::WfmShape::Wavetable;
	}
	/// @brief Gives operator @p k of @p sound its table's view (a `const dsp::fp::wavetable::View*`), or none.
	static constexpr void set_table(Sound& sound, std::size_t k, const void* view) {
		if (k < sound.ops.size()) {
			sound.ops[k].table = static_cast<const dsp::fp::wavetable::View*>(view);
		}
	}
	/// @return Operator @p k 's table kind: always a flat read.
	[[nodiscard]] static constexpr plugin::ResourceKind table_kind(const Sound& /*sound*/, std::size_t /*k*/) {
		return plugin::ResourceKind::FloatWavetable;
	}
	/// @return The render rate @p sound 's operators read at: 2 when any cell is on, else 1.
	[[nodiscard]] static constexpr uint32_t table_rate(const Sound& sound, std::size_t /*k*/) {
		return std::to_underlying(pool::wfm_shared_for(sound).rate);
	}
	/// @return A new layer's table paths, operator by operator.
	[[nodiscard]] static constexpr std::array<std::string_view, kMaxRowTables> default_tables() {
		return {"builtin:sine-saw", "builtin:harmonic-scan", "builtin:vowels",
		        "builtin:drawbars", "builtin:sine-saw",      "builtin:harmonic-scan"};
	}
	/// @return Whether a change to @p id rebuilds Shared: none of the row's params is a code path.
	[[nodiscard]] static constexpr bool shared_param(plugin::ParamId /*id*/) { return false; }
};

static_assert(engine_row<WfmRow>);

} // namespace deluge::instruments::modern::audio::rows
