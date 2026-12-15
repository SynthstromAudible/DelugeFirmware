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

#include <cstdint>
#include <string_view>
#include <utility>

namespace deluge::effects {

/// @brief A filter's circuit. The ladders come first and are contiguous; SVF_BAND is the first high-pass mode and
/// SVF_NOTCH the last low-pass one; OFF is last and means no filter.
enum class FilterMode : uint8_t {
	TRANSISTOR_12DB,
	TRANSISTOR_24DB,
	TRANSISTOR_24DB_DRIVE,
	SVF_BAND,
	SVF_NOTCH,
	HPLADDER,
	OFF,
};

/// @brief Which filter a chain's filter knob edits, in the order the file words name them (`kFilterTypeWords` in
/// effects/chain.h).
enum class FilterType : uint8_t {
	Lpf,
	Hpf,
	Eq,
};

/// @brief How many filter types there are.
inline constexpr int32_t kNumFilterTypes = std::to_underlying(FilterType::Eq) + 1;

/// @brief A group of filter modes that share one implementation: the modes of a family differ only in a variant
/// index, and a mode toggle cycles within its family.
enum class FilterFamily : uint8_t {
	LpLadder,
	Svf,
	HpLadder,
	None,
};

/// @brief The order a sound's or chain's low- and high-pass filters run in.
enum class FilterRoute : uint8_t {
	HighToLow,
	LowToHigh,
	Parallel,
};

/// @brief The mod-FX unit's effect.
enum class ModFxType : uint8_t {
	None,
	Flanger,
	Chorus,
	Phaser,
	ChorusStereo,
	Warble,
	Dimension,
	Grain,
};

/// @brief The mod-FX unit's three params, in the order the file words name them (@ref kModFxParamWords).
enum class ModFxParam : uint8_t {
	Depth,
	Feedback,
	Offset,
};

/// @brief How many mod-FX params there are.
inline constexpr int32_t kNumModFxParams = std::to_underlying(ModFxParam::Offset) + 1;

/// @brief How many modes the low-pass filter cycles through: the modes up to and including SVF_NOTCH.
inline constexpr int32_t kNumLPFModes = std::to_underlying(FilterMode::SVF_NOTCH) + 1;
/// @brief The first high-pass mode, as an index.
inline constexpr int32_t kFirstHPFMode = std::to_underlying(FilterMode::SVF_BAND);
/// @brief How many modes the high-pass filter cycles through: SVF_BAND up to, not including, OFF.
inline constexpr int32_t kNumHPFModes = std::to_underlying(FilterMode::OFF) - kFirstHPFMode;

/// @brief @p mode as a file writes it.
[[nodiscard]] constexpr std::string_view to_string(FilterMode mode) noexcept {
	switch (mode) {
	case FilterMode::TRANSISTOR_12DB:
		return "12dB";
	case FilterMode::TRANSISTOR_24DB:
		return "24dB";
	case FilterMode::TRANSISTOR_24DB_DRIVE:
		return "24dBDrive";
	case FilterMode::SVF_BAND:
		return "SVF_Band";
	case FilterMode::SVF_NOTCH:
		return "SVF_Notch";
	case FilterMode::HPLADDER:
		return "HPLadder";
	case FilterMode::OFF:
		break;
	}
	return "Off";
}

/// @brief The filter mode a file names @p text; OFF for a name no mode has.
[[nodiscard]] constexpr FilterMode parse_filter_mode(std::string_view text) noexcept {
	for (FilterMode mode : {FilterMode::TRANSISTOR_12DB, FilterMode::TRANSISTOR_24DB, FilterMode::TRANSISTOR_24DB_DRIVE,
	                        FilterMode::SVF_BAND, FilterMode::SVF_NOTCH, FilterMode::HPLADDER}) {
		if (to_string(mode) == text) {
			return mode;
		}
	}
	return FilterMode::OFF;
}

/// @brief The family a filter mode belongs to.
/// @param mode The filter mode.
/// @return The family; NONE for OFF.
[[nodiscard]] constexpr FilterFamily filter_family(FilterMode mode) noexcept {
	switch (mode) {
	case FilterMode::TRANSISTOR_12DB:
	case FilterMode::TRANSISTOR_24DB:
	case FilterMode::TRANSISTOR_24DB_DRIVE:
		return FilterFamily::LpLadder;
	case FilterMode::SVF_BAND:
	case FilterMode::SVF_NOTCH:
		return FilterFamily::Svf;
	case FilterMode::HPLADDER:
		return FilterFamily::HpLadder;
	case FilterMode::OFF:
		break;
	}
	return FilterFamily::None;
}

/// @brief @p route as a file writes it.
[[nodiscard]] constexpr std::string_view to_string(FilterRoute route) noexcept {
	switch (route) {
	case FilterRoute::HighToLow:
		return "H2L";
	case FilterRoute::LowToHigh:
		return "L2H";
	case FilterRoute::Parallel:
		break;
	}
	return "PARA";
}

/// @brief The filter route a file names @p text; PARALLEL for a name no route has.
[[nodiscard]] constexpr FilterRoute parse_filter_route(std::string_view text) noexcept {
	if (text == "H2L") {
		return FilterRoute::HighToLow;
	}
	if (text == "L2H") {
		return FilterRoute::LowToHigh;
	}
	return FilterRoute::Parallel;
}

/// @brief How many mod-FX types a type cycle runs through.
inline constexpr int32_t kNumModFxTypes = std::to_underlying(ModFxType::Grain) + 1;

/// @brief @p type as a file writes it.
[[nodiscard]] constexpr std::string_view to_string(ModFxType type) noexcept {
	switch (type) {
	case ModFxType::Flanger:
		return "flanger";
	case ModFxType::Chorus:
		return "chorus";
	case ModFxType::Phaser:
		return "phaser";
	case ModFxType::ChorusStereo:
		return "StereoChorus";
	case ModFxType::Warble:
		return "TapeWarble";
	case ModFxType::Dimension:
		return "dimension";
	case ModFxType::Grain:
		return "grainFX";
	case ModFxType::None:
		break;
	}
	return "none";
}

/// @brief The mod-FX type a file names @p text; NONE for a name no type has.
[[nodiscard]] constexpr ModFxType parse_mod_fx_type(std::string_view text) noexcept {
	for (ModFxType type : {ModFxType::Flanger, ModFxType::Chorus, ModFxType::Phaser, ModFxType::ChorusStereo,
	                       ModFxType::Warble, ModFxType::Dimension, ModFxType::Grain}) {
		if (to_string(type) == text) {
			return type;
		}
	}
	return ModFxType::None;
}

/// @brief The song reverb's model, numbered as a song file saves it.
enum class ReverbModel : uint8_t {
	Freeverb = 0, ///< Freeverb, for songs saved before there was a choice.
	Mutable = 1,  ///< The Mutable plate, a new song's.
	Digital = 2,  ///< Dattorro's plate.
};

/// @brief Whether a delay is on, and which feedback it plays. OFF holds no tapes and never renders.
enum class DelayType : uint8_t {
	Off,
	Digital,
	Analog,
};

/// @return @p type's name, as a file and an Edit write it.
[[nodiscard]] constexpr std::string_view to_string(DelayType type) noexcept {
	switch (type) {
	case DelayType::Off:
		return "off";
	case DelayType::Analog:
		return "analog";
	case DelayType::Digital:
		break;
	}
	return "digital";
}

/// @brief The delay type a file names @p text; DIGITAL for a name no type has.
[[nodiscard]] constexpr DelayType parse_delay_type(std::string_view text) noexcept {
	for (DelayType type : {DelayType::Off, DelayType::Analog}) {
		if (to_string(type) == text) {
			return type;
		}
	}
	return DelayType::Digital;
}

/// @return The type one press of the delay's feedback knob gives after @p type: digital, analog, off, digital.
[[nodiscard]] constexpr DelayType next_delay_type(DelayType type) noexcept {
	switch (type) {
	case DelayType::Digital:
		return DelayType::Analog;
	case DelayType::Analog:
		return DelayType::Off;
	case DelayType::Off:
		break;
	}
	return DelayType::Digital;
}

} // namespace deluge::effects
