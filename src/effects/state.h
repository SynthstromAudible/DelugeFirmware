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

#include "dsp/core/fixed_point.h"
#include "effects/words.h"
#include "plugin/types/sync.h"

#include <algorithm>
#include <concepts>
#include <cstdint>
#include <limits>
#include <string_view>
#include <type_traits>

namespace deluge::effects {

/// @brief The filters' circuits and their order. A sound runs its filters per voice; a host chain runs one pair.
struct FilterState {
	LpfMode lpf_mode{LpfMode::Transistor24dB};
	HpfMode hpf_mode{HpfMode::HpLadder};
	FilterRoute route{FilterRoute::HighToLow};
	bool operator==(const FilterState&) const = default;
};

/// @brief The highest clipping amount: the saturation's drive and output shift stay inside 32 bits up to it.
inline constexpr uint8_t kMaxClippingAmount = 15;

/// @brief @p amount as a clipping amount, clamped to 0 to @ref kMaxClippingAmount: a file or a setting can hold any
/// number.
[[nodiscard]] constexpr uint8_t clipping_amount_from(int64_t amount) {
	return static_cast<uint8_t>(std::clamp<int64_t>(amount, 0, kMaxClippingAmount));
}

/// @brief How hard the saturation clips: 0 is off, @ref kMaxClippingAmount the most.
struct SaturationState {
	uint8_t clipping_amount{0};
	bool operator==(const SaturationState&) const = default;
};

/// @brief The mod-FX unit's effect.
struct ModFxState {
	ModFxType type{ModFxType::None};
	bool operator==(const ModFxState&) const = default;
};

/// @brief The delay's character and, when synced, its rate.
struct DelayState {
	bool ping_pong{true};
	DelayType type{DelayType::Off};
	plugin::SyncType sync_type{plugin::SyncType::Even};
	/// The level itself (NONE = not synced); a file stores it relative to the song's input tick magnitude.
	plugin::SyncLevel sync_level{plugin::SyncLevel::Sixteenth};
	bool operator==(const DelayState&) const = default;
};

/// @brief How a stutter repeats, and whether it takes the song's settings instead of these.
struct StutterState {
	/// Saved only when false; a stutter tag without it (every older file's) reads as true.
	bool use_song_stutter{true};
	bool quantized{true};
	bool reversed{false};
	bool ping_pong{false};
	bool operator==(const StutterState&) const = default;
};

/// @brief The compressor's knob positions, each Q31 (the menu's 0–127 shifted up by 24).
struct CompressorState {
	dsp::Q<31> attack = dsp::Q<31>::from_raw(5 << 24);
	dsp::Q<31> release = dsp::Q<31>::from_raw(5 << 24);
	/// The setting. The master renders it (its knob); a sound and a track chain render their threshold param every
	/// block instead. A host chain's record and file hold the setting; a sound's file holds its param's.
	dsp::Q<31> threshold = dsp::Q<31>::from_raw(0);
	dsp::Q<31> ratio = dsp::Q<31>::from_raw(64 << 24);
	dsp::Q<31> sidechain_hpf = dsp::Q<31>::from_raw(0);
	dsp::Q<31> blend = dsp::Q<31>::max();
	bool operator==(const CompressorState&) const = default;
};

/// @brief The compressor knob a file and a setting path name by @p word: `attack`, `release`, `thresh`, `ratio`,
/// `compHPF`, else the blend (`compBlend`).
/// @param state The compressor.
/// @param word The knob's word.
/// @return The knob, a member of @p state.
template <typename State>
requires std::same_as<std::remove_const_t<State>, CompressorState>
[[nodiscard]] constexpr auto& compressor_knob(State& state, std::string_view word) {
	if (word == "attack") {
		return state.attack;
	}
	if (word == "release") {
		return state.release;
	}
	if (word == "thresh") {
		return state.threshold;
	}
	if (word == "ratio") {
		return state.ratio;
	}
	if (word == "compHPF") {
		return state.sidechain_hpf;
	}
	return state.blend;
}

/// @brief The sidechain envelope's shape and, when synced, its rate.
struct SidechainState {
	/// The envelope's attack rate as the runtime's param scaling makes it; set by the owner at construction.
	int32_t attack{0};
	/// The envelope's release rate, likewise; set by the owner at construction.
	int32_t release{0};
	plugin::SyncType sync_type{plugin::SyncType::Even};
	/// The level itself (NONE = not synced); a file stores it relative to the song's input tick magnitude. Its
	/// default depends on the song and is set by the owner at construction.
	plugin::SyncLevel sync_level{plugin::SyncLevel::None};
	bool operator==(const SidechainState&) const = default;
};

/// @brief Every setting of an owner's effects: a sound's, a kit's, an audio track's or the song master's.
struct EffectStates {
	FilterState filter;
	SaturationState saturation;
	ModFxState mod_fx;
	DelayState delay;
	StutterState stutter;
	CompressorState compressor;
	SidechainState sidechain;
	bool operator==(const EffectStates&) const = default;
};

/// @brief The effect settings a new owner takes from its song: the delay's sync level and the sidechain envelope both
/// follow the song's tick magnitude, so no constant holds them. The host works them out once from the song.
struct SongDefaults {
	plugin::SyncLevel delay_sync_level{plugin::SyncLevel::Sixteenth};
	SidechainState sidechain;
	bool operator==(const SongDefaults&) const = default;
};

/// @brief @p effects with the settings that follow the song set from @p defaults: a new owner's effects are
/// `with_song_defaults(EffectStates{}, defaults)`.
[[nodiscard]] constexpr EffectStates with_song_defaults(EffectStates effects, const SongDefaults& defaults) {
	effects.delay.sync_level = defaults.delay_sync_level;
	effects.sidechain = defaults.sidechain;
	return effects;
}

} // namespace deluge::effects
