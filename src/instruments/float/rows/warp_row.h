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

#include "instruments/float/engine_row.h"
import deluge.instruments.modern.state;
#include "plugin/instrument.h"
#include "plugin/types/engine_view.h"
#include "plugin/types/param.h"
#include "serialization/value.h"
import deluge.instruments.modern.audio.pool;

import std.compat;
import deluge.dsp.core;
import deluge.dsp.fp.envelope;
import deluge.dsp.fp.wavetable;
import deluge.dsp.fp.warp;

/// @file
/// @brief The warp engine as a float engine row: the warp source, the shaper slot and the filter/amp (an SVF and an
/// envelope amplifier, or a low-pass gate; the amp program the instrument hands it: ENV 1's, or a gate).
namespace deluge::instruments::fp {

/// @brief The warp row's params, by id.
enum class WarpParam : uint32_t {
	Osc1Level,     ///< Osc 1 in the mix, 0 to 1.
	Osc2Level,     ///< Osc 2 in the mix, 0 to 1.
	NoiseLevel,    ///< Noise in the mix, 0 to 1.
	Osc2Transpose, ///< Osc 2's pitch over osc 1's, semitones, −48 to 48.
	Slot1aDepth,   ///< Osc 1 slot A's depth, 0 to 1.
	Slot1bDepth,   ///< Osc 1 slot B's depth, 0 to 1.
	Slot2aDepth,   ///< Osc 2 slot A's depth, 0 to 1.
	Slot2bDepth,   ///< Osc 2 slot B's depth, 0 to 1.
	Slot1aWet,     ///< Osc 1 slot A's dry/wet, 0 to 1.
	Slot1bWet,     ///< Osc 1 slot B's dry/wet, 0 to 1.
	Slot2aWet,     ///< Osc 2 slot A's dry/wet, 0 to 1.
	Slot2bWet,     ///< Osc 2 slot B's dry/wet, 0 to 1.
	Cutoff,        ///< The SVF's cutoff, Hz, 20 to 20000.
	Resonance,     ///< The SVF's Q, 0.5 to 40.
	ShaperAmount,  ///< The shaper slot's amount, 0 to 1.
	LpgLevel,      ///< The LPG's level: its vactrol's target (FOLLOW) or strike (STRIKE), 0 to 1.
	LpgColour,     ///< The LPG's colour, 0 to 1.
	LpgDecay,      ///< The LPG's decay, 0 to 1.
};
inline constexpr uint32_t kWarpParamCount = static_cast<uint32_t>(WarpParam::LpgDecay) + 1;

namespace detail {
/// @brief The warp controls of each lane of V from the row's @p values (by id, a lane per part) and each lane's note
/// in @p parts: the pitch per lane by std::exp2, exactly, the rest as V.
template <class V>
[[nodiscard]] instruments::modern::audio::pool::WarpPartControlsT<V>
warp_controls(std::span<const V> values, std::span<const PartInput, dsp::kLanesOf<V>> parts, const RowContext& context);
} // namespace detail

/// @brief The warp engine row.
struct WarpRow {
	static constexpr std::string_view kName = "warp";                              ///< The engine's name in files.
	static constexpr plugin::EngineKind kViewKind = plugin::EngineKind::FloatWarp; ///< What its engine view reads as.
	using Sound = instruments::modern::audio::pool::WarpSound;
	using Chain = instruments::modern::audio::pool::WarpToneChain;
	using Shared = std::tuple<instruments::modern::audio::pool::WarpStage::Shared,
	                          instruments::modern::audio::pool::ShaperStage::Shared,
	                          instruments::modern::audio::pool::FilterAmpStage::Shared>;
	using Settings =
	    std::tuple<instruments::modern::audio::pool::NoSettings, instruments::modern::audio::pool::NoSettings,
		           instruments::modern::audio::pool::FilterAmpStage::SettingsT>;
	template <class V>
	using BlocksT = std::tuple<instruments::modern::audio::pool::WarpStage::BlockT<V>,
	                           instruments::modern::audio::pool::ShaperStage::BlockT<V>,
	                           instruments::modern::audio::pool::FilterAmpStage::BlockT<V>>;
	using Blocks = BlocksT<dsp::f32>;

	/// @brief Builds the saw and triangle bands the warp oscillator reads (once; off the audio tier).
	static void prepare();
	/// @return The row's params, ids 0 to kWarpParamCount − 1.
	[[nodiscard]] static std::span<const plugin::FloatParam> params();
	/// @return The pool's Shared for @p sound: its code paths.
	[[nodiscard]] static Shared shared_for(const Sound& sound, std::span<const float> values,
	                                       const RowContext& context);
	/// @return The pool's settings: @p amp, the amp envelope's program.
	[[nodiscard]] static Settings settings_for(const Sound& sound, const dsp::fp::Program& amp,
	                                           const RowContext& context);
	/// @return No line per voice: the engine keeps none.
	[[nodiscard]] static std::size_t line_bytes(const Sound& /*sound*/) { return 0; }
	/// @return The bank costs a pool for @p sound books.
	[[nodiscard]] static instruments::modern::audio::pool::CostTable costs_for(const Sound& sound);
	/// @brief A bank's block controls, lane l from the row's @p values (by id, as V) and the note of `parts[l]`: once
	/// per bank, the coefficients over its lanes. V is f32 (one part), Pack<f32, 2> or Pack<f32, 4>.
	template <class V>
	static void controls(const Shared& shared, std::span<const V> values,
	                     std::span<const PartInput, dsp::kLanesOf<V>> parts, const RowContext& context,
	                     BlocksT<V>& blocks);
	/// @return @p sound as the state's value: each oscillator's shape, slots and SUPER count, the noise and the tone.
	[[nodiscard]] static serialization::Value encode_sound(const Sound& sound);
	/// @brief Reads @p value into @p sound, keeping what it lacks. @return false on a value it cannot read.
	static bool decode_sound(const serialization::Value& value, Sound& sound);
	/// @return Whether oscillator @p k of @p sound reads a user wavetable.
	[[nodiscard]] static bool reads_table(const Sound& sound, std::size_t k) {
		if (k >= sound.osc.size()) {
			return false; // the layer asks for every table slot; the warp row has two oscillators
		}
		const auto shape = sound.osc[k].shape;
		return shape == dsp::fp::warp::Shape::WAVETABLE || shape == dsp::fp::warp::Shape::WAVETABLE_2D;
	}
	/// @brief Gives oscillator @p k of @p sound its table's view (a `const dsp::fp::wavetable::View*`), or none.
	static void set_table(Sound& sound, std::size_t k, const void* view) {
		if (k >= sound.osc.size()) {
			return;
		}
		sound.osc[k].table = static_cast<const dsp::fp::wavetable::View*>(view);
	}
	/// @return Oscillator @p k 's table kind: rotating for WAVETABLE_2D, else flat.
	[[nodiscard]] static plugin::ResourceKind table_kind(const Sound& sound, std::size_t k) {
		return k < sound.osc.size() && sound.osc[k].shape == dsp::fp::warp::Shape::WAVETABLE_2D
		           ? plugin::ResourceKind::FloatWavetable2D
				   : plugin::ResourceKind::FloatWavetable;
	}
	/// @return The render rate @p sound 's oscillators read at: 2 when a slot runs at 2×, else 1.
	[[nodiscard]] static uint32_t table_rate(const Sound& sound, std::size_t /*k*/) {
		return std::to_underlying(instruments::modern::audio::pool::warp_shared_for(sound).rate);
	}
	/// @return A new layer's table paths: both oscillators Sine → Saw.
	[[nodiscard]] static std::array<std::string_view, modern::state::kMaxRowTables> default_tables() {
		return {"builtin:sine-saw", "builtin:sine-saw", "", "", "", ""};
	}
	/// @return Whether a change to @p id rebuilds Shared: none of the row's params is a code path.
	[[nodiscard]] static bool shared_param(plugin::ParamId /*id*/) { return false; }
};

static_assert(float_engine_row<WarpRow>);

} // namespace deluge::instruments::fp
