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

#include <algorithm>
#include <array>
#include <cstdint>
#include <iterator>
#include <string_view>
#include <utility>

namespace deluge::effects {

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

/// @brief A low-pass filter's circuit, in the order its mode menu lists them; Off is no filter.
enum class LpfMode : uint8_t {
	Transistor12dB,
	Transistor24dB,
	Transistor24dBDrive,
	SvfBand,
	SvfNotch,
	Off,
};

/// @brief A high-pass filter's circuit, in the order its mode menu lists them; Off is no filter.
enum class HpfMode : uint8_t {
	SvfBand,
	SvfNotch,
	HpLadder,
	Off,
};

/// @brief The low-pass circuits a mode change cycles through, in menu order (Off is not among them).
inline constexpr std::array kLpfModes{LpfMode::Transistor12dB, LpfMode::Transistor24dB, LpfMode::Transistor24dBDrive,
                                      LpfMode::SvfBand, LpfMode::SvfNotch};
/// @brief The high-pass circuits a mode change cycles through, in menu order (Off is not among them).
inline constexpr std::array kHpfModes{HpfMode::SvfBand, HpfMode::SvfNotch, HpfMode::HpLadder};

/// @brief The low-pass mode a mode change moves to from @p mode: the next circuit, wrapping. From Off it is
/// 24dBDrive, where the device has always gone.
[[nodiscard]] constexpr LpfMode next_mode(LpfMode mode) noexcept {
	if (mode == LpfMode::Off) {
		return LpfMode::Transistor24dBDrive;
	}
	const auto* const at = std::ranges::find(kLpfModes, mode);
	return std::next(at) == kLpfModes.end() ? kLpfModes.front() : *std::next(at);
}

/// @brief The high-pass mode a mode change moves to from @p mode: the next circuit, wrapping. From Off it is
/// SVF_Notch, where the device has always gone.
[[nodiscard]] constexpr HpfMode next_mode(HpfMode mode) noexcept {
	if (mode == HpfMode::Off) {
		return HpfMode::SvfNotch;
	}
	const auto* const at = std::ranges::find(kHpfModes, mode);
	return std::next(at) == kHpfModes.end() ? kHpfModes.front() : *std::next(at);
}

/// @brief @p mode as a file writes it.
[[nodiscard]] constexpr std::string_view to_string(LpfMode mode) noexcept {
	switch (mode) {
	case LpfMode::Transistor12dB:
		return "12dB";
	case LpfMode::Transistor24dB:
		return "24dB";
	case LpfMode::Transistor24dBDrive:
		return "24dBDrive";
	case LpfMode::SvfBand:
		return "SVF_Band";
	case LpfMode::SvfNotch:
		return "SVF_Notch";
	case LpfMode::Off:
		break;
	}
	return "Off";
}

/// @brief @p mode as a file writes it.
[[nodiscard]] constexpr std::string_view to_string(HpfMode mode) noexcept {
	switch (mode) {
	case HpfMode::SvfBand:
		return "SVF_Band";
	case HpfMode::SvfNotch:
		return "SVF_Notch";
	case HpfMode::HpLadder:
		return "HPLadder";
	case HpfMode::Off:
		break;
	}
	return "Off";
}

/// @brief The low-pass mode a file names @p text; Off for a word no low-pass circuit has (a high-pass's included).
[[nodiscard]] constexpr LpfMode parse_lpf_mode(std::string_view text) noexcept {
	const auto* const at = std::ranges::find(kLpfModes, text, [](LpfMode mode) { return to_string(mode); });
	return at == kLpfModes.end() ? LpfMode::Off : *at;
}

/// @brief The high-pass mode a file names @p text; Off for a word no high-pass circuit has (a low-pass's included).
[[nodiscard]] constexpr HpfMode parse_hpf_mode(std::string_view text) noexcept {
	const auto* const at = std::ranges::find(kHpfModes, text, [](HpfMode mode) { return to_string(mode); });
	return at == kHpfModes.end() ? HpfMode::Off : *at;
}

/// @brief The family a low-pass mode belongs to; None for Off.
[[nodiscard]] constexpr FilterFamily filter_family(LpfMode mode) noexcept {
	switch (mode) {
	case LpfMode::Transistor12dB:
	case LpfMode::Transistor24dB:
	case LpfMode::Transistor24dBDrive:
		return FilterFamily::LpLadder;
	case LpfMode::SvfBand:
	case LpfMode::SvfNotch:
		return FilterFamily::Svf;
	case LpfMode::Off:
		break;
	}
	return FilterFamily::None;
}

/// @brief The family a high-pass mode belongs to; None for Off.
[[nodiscard]] constexpr FilterFamily filter_family(HpfMode mode) noexcept {
	switch (mode) {
	case HpfMode::SvfBand:
	case HpfMode::SvfNotch:
		return FilterFamily::Svf;
	case HpfMode::HpLadder:
		return FilterFamily::HpLadder;
	case HpfMode::Off:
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
