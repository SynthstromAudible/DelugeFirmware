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

/// @file
/// @brief The float instrument's resonator engine row: an exciter into a resonator per voice (the FIR string first),
/// its lines in the pool's slots, then the shaper and the filter/amp.
namespace deluge::instruments::fp {

// The macros: one set every resonator kind reads its own way
// (docs/superpowers/specs/2026-12-07-resonator-macros-design.md), so a param's id, saved value and cables mean the same
// control whatever the kind. Stable from here on.
inline constexpr uint32_t kResonatorExciterLevel = 0;   ///< The exciter's level, 0 to 1.
inline constexpr uint32_t kResonatorExciterShape = 1;   ///< The exciter's shape, 0 to 1: decay, width or density.
inline constexpr uint32_t kResonatorDecay = 2;          ///< Seconds to fall 60 dB, 0.05 to 30, whatever the pitch.
inline constexpr uint32_t kResonatorBrightness = 3;     ///< The loop's brightness, 0 (darkest) to 1.
inline constexpr uint32_t kResonatorPosition = 4;       ///< Where it is heard or struck, 0 to 1 (String: a pickup).
inline constexpr uint32_t kResonatorStructure = 5;      ///< The kind's structure, 0 to 1 (String: none yet).
inline constexpr uint32_t kResonatorCharacter = 6;      ///< The kind's character, 0 to 1 (String: none yet).
inline constexpr uint32_t kResonatorReleaseDamping = 7; ///< Once released, the loop's gain falls by this share.
inline constexpr uint32_t kResonatorCutoff = 8;         ///< The SVF's cutoff, Hz, 20 to 20000.
inline constexpr uint32_t kResonatorResonance = 9;      ///< The SVF's Q, 0.5 to 40.
inline constexpr uint32_t kResonatorShaperAmount = 10;  ///< The shaper slot's amount, 0 to 1.
inline constexpr uint32_t kResonatorLpgLevel = 11;      ///< The LPG's level, 0 to 1.
inline constexpr uint32_t kResonatorLpgColour = 12;     ///< The LPG's colour, 0 to 1.
inline constexpr uint32_t kResonatorLpgDecay = 13;      ///< The LPG's decay, 0 to 1.
// The kinds, as settings: stepped by name, saved with the sound, never automated or cabled; an edit rewrites the
// sound, so it reaches the next notes.
inline constexpr uint32_t kResonatorExciter = 14;    ///< The exciter kind: Noise, Mallet, Grains (ExciterKind).
inline constexpr uint32_t kResonatorResonator = 15;  ///< The resonator kind: String (ResonatorKind).
inline constexpr uint32_t kResonatorParamCount = 16; ///< The row's params.

/// @brief The resonator engine row.
struct ResonatorRow {
	static constexpr std::string_view kName = "resonator"; ///< The engine's name in files.
	static constexpr plugin::EngineKind kViewKind =
	    plugin::EngineKind::FloatResonator; ///< What its engine view reads as.
	/// @brief The resonator's engine-view extras for a voice @p age_samples old: `[0]` the seconds since its strike,
	/// `[1..16]` its mode levels (NaN: the string has no modes of its own yet).
	static void report(uint32_t age_samples, const RowContext& context,
	                   std::array<float, plugin::kEngineViewExtra>& extra) {
		extra[0] = static_cast<float>(age_samples) / context.sample_rate;
		std::fill(extra.begin() + 1, extra.begin() + 17, std::numeric_limits<float>::quiet_NaN());
	}
	using Sound = instruments::modern::audio::pool::ResonatorSound;
	using Chain = instruments::modern::audio::pool::ResonatorToneChain;
	using Shared = std::tuple<instruments::modern::audio::pool::ResonatorStage::Shared,
	                          instruments::modern::audio::pool::ShaperStage::Shared,
	                          instruments::modern::audio::pool::FilterAmpStage::Shared>;
	using Settings = std::tuple<instruments::modern::audio::pool::ResonatorStage::SettingsT,
	                            instruments::modern::audio::pool::NoSettings,
	                            instruments::modern::audio::pool::FilterAmpStage::SettingsT>;
	template <class V>
	using BlocksT = std::tuple<instruments::modern::audio::pool::ResonatorStage::BlockT<V>,
	                           instruments::modern::audio::pool::ShaperStage::BlockT<V>,
	                           instruments::modern::audio::pool::FilterAmpStage::BlockT<V>>;
	using Blocks = BlocksT<dsp::f32>;

	/// @brief Builds the shaper's curves (once; off the audio tier).
	static void prepare();
	/// @return The row's params, ids 0 to kResonatorParamCount − 1.
	[[nodiscard]] static std::span<const plugin::FloatParam> params();
	/// @return The pool's Shared for @p sound: the tone's kinds (the resonator keeps none).
	[[nodiscard]] static Shared shared_for(const Sound& sound, std::span<const float> values,
	                                       const RowContext& context);
	/// @return The pool's settings: @p sound's kinds, which each part takes at its start, and @p amp.
	[[nodiscard]] static Settings settings_for(const Sound& sound, const dsp::fp::Program& amp,
	                                           const RowContext& context);
	/// @return Each slot's line for @p sound's resonator, in bytes.
	[[nodiscard]] static std::size_t line_bytes(const Sound& sound) {
		return instruments::modern::audio::pool::ResonatorStage::line_bytes(sound.resonator);
	}
	/// @return The bank costs a pool for @p sound books.
	[[nodiscard]] static instruments::modern::audio::pool::CostTable costs_for(const Sound& sound);
	/// @brief A bank's block controls, lane l from the row's @p values (by id, as V) and the note of `parts[l]`.
	template <class V>
	static void controls(const Shared& shared, std::span<const V> values,
	                     std::span<const PartInput, dsp::kLanesOf<V>> parts, const RowContext& context,
	                     BlocksT<V>& blocks);
	/// @return @p sound as the state's value: its exciter and resonator, and its tone.
	[[nodiscard]] static serialization::Value encode_sound(const Sound& sound);
	/// @brief Reads @p value into @p sound, keeping what it lacks. @return false on a value or kind it cannot read.
	static bool decode_sound(const serialization::Value& value, Sound& sound);
	/// @return No table: the resonator reads none.
	[[nodiscard]] static bool reads_table(const Sound& /*sound*/, std::size_t /*k*/) { return false; }
	static void set_table(Sound& /*sound*/, std::size_t /*k*/, const void* /*view*/) {}
	/// @return A flat read: never asked, the resonator reads no table.
	[[nodiscard]] static plugin::ResourceKind table_kind(const Sound& /*sound*/, std::size_t /*k*/) {
		return plugin::ResourceKind::FloatWavetable;
	}
	/// @return The base render rate: never asked, the resonator reads no table.
	[[nodiscard]] static uint32_t table_rate(const Sound& /*sound*/, std::size_t /*k*/) { return 1; }
	/// @return No table paths: a new layer leases none.
	[[nodiscard]] static std::array<std::string_view, modern::state::kMaxRowTables> default_tables() { return {}; }
	/// @brief Sets setting param @p id of @p sound to step @p value (rounded, held to its kinds). @return Whether the
	/// sound changed: false for an id that is not a setting, or the kind it already has.
	static bool set_setting(Sound& sound, plugin::ParamId id, float value);
	/// @return Setting param @p id's step in @p sound (0 for an id that is not a setting).
	[[nodiscard]] static float setting_value(const Sound& sound, plugin::ParamId id);
	/// @return Whether a change to @p id rebuilds Shared: none of the row's params is a code path.
	[[nodiscard]] static bool shared_param(plugin::ParamId /*id*/) { return false; }
};

static_assert(float_engine_row<ResonatorRow>);

} // namespace deluge::instruments::fp
