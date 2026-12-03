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
#include "plugin/instrument.h"
#include "serialization/value.h"
#include "synth/pool/blep_voice.h"
#include "synth/pool/warp_voice.h"

#include <cstdint>
#include <span>
#include <string_view>
#include <tuple>

/// @file
/// @brief The warp engine as a float engine row: the warp source, an SVF and an envelope amplifier.
namespace deluge::instruments::fp {

/// @brief The warp row's params, by id.
enum class WarpParam : uint32_t {
	OSC1_LEVEL,     ///< Osc 1 in the mix, 0 to 1.
	OSC2_LEVEL,     ///< Osc 2 in the mix, 0 to 1.
	NOISE_LEVEL,    ///< Noise in the mix, 0 to 1.
	OSC2_TRANSPOSE, ///< Osc 2's pitch over osc 1's, semitones, −48 to 48.
	SLOT1A_DEPTH,   ///< Osc 1 slot A's depth, 0 to 1.
	SLOT1B_DEPTH,   ///< Osc 1 slot B's depth, 0 to 1.
	SLOT2A_DEPTH,   ///< Osc 2 slot A's depth, 0 to 1.
	SLOT2B_DEPTH,   ///< Osc 2 slot B's depth, 0 to 1.
	SLOT1A_WET,     ///< Osc 1 slot A's dry/wet, 0 to 1.
	SLOT1B_WET,     ///< Osc 1 slot B's dry/wet, 0 to 1.
	SLOT2A_WET,     ///< Osc 2 slot A's dry/wet, 0 to 1.
	SLOT2B_WET,     ///< Osc 2 slot B's dry/wet, 0 to 1.
	CUTOFF,         ///< The SVF's cutoff, Hz, 20 to 20000.
	RESONANCE,      ///< The SVF's Q, 0.5 to 40.
	ATTACK,         ///< The amp envelope's attack, seconds, 0.0005 to 10.
	DECAY,          ///< Its decay, seconds, 0.0005 to 10.
	SUSTAIN,        ///< Its sustain level, 0 to 1.
	RELEASE,        ///< Its release, seconds, 0.0005 to 10.
};
inline constexpr uint32_t kWarpParamCount = static_cast<uint32_t>(WarpParam::RELEASE) + 1;

namespace detail {
/// @brief A part's warp controls from the row's @p values and its note.
[[nodiscard]] synth::fp::WarpPartControls warp_controls(std::span<const float> values, const PartInput& part,
                                                        const RowContext& context);
} // namespace detail

/// @brief The warp engine row.
struct WarpRow {
	static constexpr std::string_view kName = "warp"; ///< The engine's name in files.
	using Sound = synth::fp::WarpSound;
	using Chain = synth::fp::WarpVoiceChain;
	using Shared = std::tuple<synth::fp::WarpStage::Shared, synth::fp::SvfStage::Shared, synth::fp::AmpStage::Shared>;
	using Settings = std::tuple<synth::fp::NoSettings, synth::fp::NoSettings, synth::fp::AmpStage::SettingsT>;
	using Blocks = std::tuple<synth::fp::WarpStage::BlockT<dsp::f32>, synth::fp::SvfStage::BlockT<dsp::f32>,
	                          synth::fp::AmpStage::BlockT<dsp::f32>>;

	/// @brief Builds the saw and triangle bands the warp oscillator reads (once; off the audio tier).
	static void prepare();
	/// @return The row's params, ids 0 to kWarpParamCount − 1.
	[[nodiscard]] static std::span<const plugin::FloatParam> params();
	/// @return The pool's Shared for @p sound: its code paths.
	[[nodiscard]] static Shared shared_for(const Sound& sound, std::span<const float> values,
	                                       const RowContext& context);
	/// @return The pool's settings: the envelope from @p values.
	[[nodiscard]] static Settings settings_for(std::span<const float> values, const RowContext& context);
	/// @return The bank costs a pool for @p sound books.
	[[nodiscard]] static synth::fp::CostTable costs_for(const Sound& sound);
	/// @brief A part's block controls.
	static void controls(const Shared& shared, std::span<const float> values, const PartInput& part,
	                     const RowContext& context, Blocks& blocks);
	/// @return @p sound as the state's value: each oscillator's shape, slots and SUPER count, and the noise.
	[[nodiscard]] static serialization::Value encode_sound(const Sound& sound);
	/// @brief Reads @p value into @p sound, keeping what it lacks. @return false on a value it cannot read.
	static bool decode_sound(const serialization::Value& value, Sound& sound);
	/// @return Whether oscillator @p k of @p sound reads a user wavetable.
	[[nodiscard]] static bool reads_table(const Sound& sound, std::size_t k) {
		const auto shape = sound.osc[k].shape;
		return shape == dsp::fp::warp::Shape::WAVETABLE || shape == dsp::fp::warp::Shape::WAVETABLE_2D;
	}
	/// @brief Gives oscillator @p k of @p sound its table's view (a `const dsp::fp::wavetable::View*`), or none.
	static void set_table(Sound& sound, std::size_t k, const void* view) {
		sound.osc[k].table = static_cast<const dsp::fp::wavetable::View*>(view);
	}
	/// @return Whether a change to @p id rebuilds Shared: none of the row's params is a code path.
	[[nodiscard]] static bool shared_param(plugin::ParamId /*id*/) { return false; }
	/// @return Whether a change to @p id rebuilds the settings new notes take (the envelope's params).
	[[nodiscard]] static bool settings_param(plugin::ParamId id) {
		return id.value >= static_cast<uint32_t>(WarpParam::ATTACK) && id.value < kWarpParamCount;
	}
};

static_assert(float_engine_row<WarpRow>);

} // namespace deluge::instruments::fp
