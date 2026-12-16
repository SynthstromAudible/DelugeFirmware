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

#include "effects/slot_state.h"
#include "plugin/types/mod_space.h"
#include "plugin/types/param.h"
#include "plugin/types/voice_priority.h"
#include "synth/matrix_float/descriptors.h"
#include "synth/matrix_float/envelope.h"
#include "synth/matrix_float/lfo.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>
#include <tuple>
#include <variant>

/// @file
/// @brief The float instrument's state: its structure (layers, their engines and ranges, polyphony, their slot chains),
/// which picks code and memory. Continuous values are params.
namespace deluge::instruments::fp {

inline constexpr std::size_t kMaxLayers = 4;      ///< Layers in one instrument.
inline constexpr std::size_t kMaxPolyphony = 16;  ///< Voices in one layer.
inline constexpr std::size_t kMaxRowParams = 144; ///< Params one engine row may publish.
inline constexpr std::size_t kMaxRowTables = 6;   ///< Tables one layer's row may read (a Wavetable FM row's six).
inline constexpr std::size_t kPathLength = 64;    ///< A resource path's longest form, with its terminator.
inline constexpr uint32_t kLayerShift = 16;       ///< A layer's params are its row's ids plus layer << kLayerShift.
inline constexpr uint32_t kLevelParam = 0x100;    ///< A layer's level, 0 to 1 (plus layer << kLayerShift).
inline constexpr uint32_t kPanParam = 0x101;      ///< A layer's pan, −1 to 1 (plus layer << kLayerShift).
inline constexpr uint32_t kDepthParam = 0x102;    ///< A layer's 16 depth slots, −1 to 1 (plus slot, plus the layer's).
inline constexpr uint32_t kMacroParam = 0x112;    ///< A layer's 4 macros, 0 to 1 (plus macro, plus the layer's).
inline constexpr uint32_t kLfoRateParam = 0x116;  ///< A layer's 4 LFO rates in Hz (plus LFO, plus the layer's).
inline constexpr uint32_t kGainParam = 0x11A;    ///< A part's gain, 0 to 1, times the layer's level (plus the layer's).
inline constexpr uint32_t kEnvParam = 0x11B;     ///< A layer's 4 envelopes' attack, hold, decay, sustain, release (plus
                                                 ///< 5·envelope + stage, plus the layer's).
inline constexpr uint32_t kSlotParam = 0x200;    ///< A layer's post-sum slot params: plus 32·slot id + the param's
                                                 ///< index in its kind (dry/wet at 31), plus the layer's.
inline constexpr uint32_t kSlotParamStride = 32; ///< Param indices one slot spans.
inline constexpr std::size_t kLayerParamCount = 47; ///< A layer's own: level, pan, slots, macros, LFO rates, gain,
                                                    ///< envelopes.

/// @brief A new layer's cable: velocity onto its parts' gain (a SCALE param, 1 unmodulated) on depth slot 1 (1 by
/// default), squared by its curve of a half: a factor of velocity², times the layer's level.
inline constexpr synth::matrix_float::Cable kVelocityCable{.source = synth::matrix_float::Source::Velocity,
                                                           .target = static_cast<uint16_t>(kGainParam),
                                                           .slot = 0,
                                                           .curve = 0.5f};

/// @brief A new layer's second cable: ENV 1 onto its parts' gain on the last depth slot, 16 (1 by default), which
/// the pool applies sample by sample: the amp envelope. Slots 2 to 15 stay free for a layer's own cables.
inline constexpr synth::matrix_float::Cable kEnvelopeCable{
    .source = synth::matrix_float::Source::Env1, .target = static_cast<uint16_t>(kGainParam), .slot = 15};

/// @brief A new layer's envelopes: four ADSRs, one per part.
inline constexpr std::array<synth::matrix_float::EnvSettings, 4> kDefaultEnvelopes{};

/// @brief A new layer's LFOs: 1 and 3 one for the layer, free-running sines; 2 and 4 one per part, restarted by
/// its note, triangles.
inline constexpr std::array<synth::matrix_float::LfoSettings, 4> kDefaultLfos{{
    {.scope = plugin::ModScope::Layer},
    {.scope = plugin::ModScope::Part,
     .trigger = synth::matrix_float::LfoTrigger::Note,
     .shape = synth::matrix_float::LfoShape::Triangle},
    {.scope = plugin::ModScope::Layer},
    {.scope = plugin::ModScope::Part,
     .trigger = synth::matrix_float::LfoTrigger::Note,
     .shape = synth::matrix_float::LfoShape::Triangle},
}};

/// @brief The keys a layer plays, inclusive.
struct KeyRange {
	uint8_t low = 0;    ///< 0 to 127.
	uint8_t high = 127; ///< 0 to 127.
	bool operator==(const KeyRange&) const = default;
};
/// @brief The velocities a layer plays, inclusive.
struct VelocityRange {
	float low = 0.f;  ///< 0 to 1.
	float high = 1.f; ///< 0 to 1.
	bool operator==(const VelocityRange&) const = default;
};

/// @brief A resource path, fixed-size so a state copies between tiers without allocating; empty is none.
struct Path {
	std::array<char, kPathLength> text{};
	[[nodiscard]] std::string_view view() const { return {text.data(), std::string_view{text.data()}.size()}; }
	[[nodiscard]] bool empty() const { return text[0] == '\0'; }
	/// @brief Sets @p path, cut to kPathLength − 1 characters.
	void set(std::string_view path) {
		text = {};
		const std::size_t n = path.size() < kPathLength - 1 ? path.size() : kPathLength - 1;
		for (std::size_t i = 0; i < n; ++i) {
			text[i] = path[i];
		}
	}
	bool operator==(const Path&) const = default;
};

/// @brief Row R's new-layer table paths (R::default_tables()) as paths.
template <class R>
[[nodiscard]] std::array<Path, kMaxRowTables> default_paths() {
	std::array<Path, kMaxRowTables> paths{};
	const std::array<std::string_view, kMaxRowTables> names = R::default_tables();
	for (std::size_t k = 0; k < kMaxRowTables; ++k) {
		paths[k].set(names[k]);
	}
	return paths;
}

/// @brief The instrument's state over the engine rows Rows.
template <class... Rows>
struct State {
	/// @brief One layer: an engine row's sound, the notes it plays and its voices.
	struct Layer {
		std::variant<typename Rows::Sound...> engine{}; ///< Which row plays the layer, and its sound.
		KeyRange keys{};
		VelocityRange velocities{};
		uint8_t polyphony = 8; ///< Voices, 1 to kMaxPolyphony.
		/// Each oscillator's table, where its row reads one: a new layer's are its (first) row's built-ins.
		std::array<Path, kMaxRowTables> wavetables = default_paths<std::tuple_element_t<0, std::tuple<Rows...>>>();
		/// Its mod matrix's cables, the first cable_count: velocity and ENV 1 onto the parts' gain, for a new layer.
		std::array<synth::matrix_float::Cable, synth::matrix_float::kMaxCables> cables{kVelocityCable, kEnvelopeCable};
		uint8_t cable_count = 2;
		std::array<synth::matrix_float::LfoSettings, 4> lfos = kDefaultLfos;           ///< Its LFOs' kinds.
		std::array<synth::matrix_float::EnvSettings, 4> envelopes = kDefaultEnvelopes; ///< Its envelopes' kinds.
		effects::ChainState slots{}; ///< Its post-sum chain: the effects its summed voices run through.
	};
	std::array<Layer, kMaxLayers> layers{};
	uint8_t layer_count = 1; ///< 1 to kMaxLayers.
	plugin::VoicePriority priority = plugin::VoicePriority::Medium;
};

/// @brief A new layer playing row R: its sound R's default, its table paths R's built-ins.
template <class R, class... Rows>
[[nodiscard]] State<Rows...>::Layer layer_for() {
	typename State<Rows...>::Layer layer;
	layer.engine = typename R::Sound{};
	layer.wavetables = default_paths<R>();
	return layer;
}

} // namespace deluge::instruments::fp
