/*
 * Copyright © 2015-2023 Synthstrom Audible Limited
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

#include "definitions_cxx.hpp"
#include "gui/l10n/strings.h"
#include "util/misc.h"
#include <algorithm>

// non namespaced
enum class FilterMode {
	TRANSISTOR_12DB,
	TRANSISTOR_24DB,
	TRANSISTOR_24DB_DRIVE, // filter logic relies on ladders being first and contiguous
	LPG,      // Lowpass gate: LPF slot and voices only, so it sits before the first HPF mode (see lpfModeToOption).
	          // Songs store modes by name (filterMap), not number
	SID_6581, // The SID's filter (SidFilter), with each chip's cutoff curve: LPF slot only
	SID_8580,
	SVF_BAND,  // first HPF mode
	SVF_NOTCH, // last LPF mode
	HPLADDER,
	OFF, // Keep last as a sentinel. Signifies that the filter is not on, used for filter reset logic
};
constexpr int32_t kNumFilterModes = util::to_underlying(FilterMode::OFF) + 1;
constexpr FilterMode kLastLadder = FilterMode::TRANSISTOR_24DB_DRIVE;
constexpr int32_t kNumLPFModes = util::to_underlying(FilterMode::SVF_NOTCH) + 1;
constexpr FilterMode lastLpfMode = FilterMode::SVF_NOTCH;
constexpr FilterMode firstHPFMode = FilterMode::SVF_BAND;
constexpr int32_t kFirstHPFMode = util::to_underlying(FilterMode::SVF_BAND);
constexpr int32_t kNumHPFModes = util::to_underlying(FilterMode::OFF) - kFirstHPFMode;

/// The LPF slot's menu lists its modes in FilterMode's order, with Off last. The lowpass gate is only offered where
/// there are voices to run it (synths and kit rows: ModControllableAudio::offersLowpassGate), so elsewhere - kits'
/// own filters, audio clips, the song - it's left out and the options after it move up one.
constexpr int32_t lpfModeToOption(FilterMode mode, bool withLowpassGate) {
	int32_t option = std::min<int32_t>(util::to_underlying(mode), kNumLPFModes); // Off sits past the HPF-only modes
	return (!withLowpassGate && option > util::to_underlying(FilterMode::LPG)) ? option - 1 : option;
}
constexpr FilterMode optionToLPFMode(int32_t option, bool withLowpassGate) {
	if (!withLowpassGate && option >= util::to_underlying(FilterMode::LPG)) {
		option++;
	}
	return (option >= kNumLPFModes) ? FilterMode::OFF : static_cast<FilterMode>(option);
}
/// Whether an LPF in @p mode is heard even with its frequency all the way up (and its morph at 0), where the others
/// are left out as they'd make no difference: the hot ladder's drive, and the SID's filter, whose cutoff tops out at
/// 18 kHz (the 6581) or 12.5 kHz (the 8580)
constexpr bool lpfRunsFullyOpen(FilterMode mode) {
	return mode == FilterMode::TRANSISTOR_24DB_DRIVE || mode == FilterMode::SID_6581 || mode == FilterMode::SID_8580;
}

enum class FilterRoute {
	HIGH_TO_LOW,
	LOW_TO_HIGH,
	PARALLEL,
};

constexpr int32_t kNumFilterRoutes = util::to_underlying(FilterRoute::PARALLEL) + 1;

FilterRoute stringToFilterRoute(char const* string);
char const* filterRouteToString(FilterRoute route);

char const* lpfTypeToString(FilterMode lpfType);
FilterMode stringToLPFType(char const* string);

namespace deluge::dsp::filter {

// in FilterMode's order (SpecificFilter::toMode() counts through them)
enum class FilterFamily { LP_LADDER, LPG, SID, SVF, HP_LADDER, NONE };
constexpr uint8_t kNumFamilies = 5;
enum LpLadderType { LP12, LP24, DRIVE };
constexpr uint8_t kNumLadders = 3;
constexpr uint8_t kNumLPGs = 1;
enum SidType { SID6581, SID8580 };
constexpr uint8_t kNumSid = 2;
enum SVFType { BAND, NOTCH };
constexpr uint8_t kNumSVF = 2;
enum HPFType { HP12 };
constexpr uint8_t kNumHPLadders = 1;

using specificFilterType = uint8_t;
// must match order of filter family declaration for indexing to work
constexpr uint8_t numForVariant[kNumFamilies] = {kNumLadders, kNumLPGs, kNumSid, kNumSVF, kNumHPLadders};

/// A filters family (types which can all share an implementation for toggling) and specific type within that family
class SpecificFilter {
public:
	SpecificFilter() = default;
	/// Construct a filtertype from a mode
	SpecificFilter(FilterMode mode) {
		switch (mode) {
		case FilterMode::OFF:
			family = FilterFamily::NONE;
			type = LpLadderType::LP12;
			break;
		case FilterMode::HPLADDER:
			family = FilterFamily::HP_LADDER;
			type = HPFType::HP12;
			break;
		case FilterMode::SVF_BAND:
			family = FilterFamily::SVF;
			type = SVFType::BAND;
			break;
		case FilterMode::SVF_NOTCH:
			family = FilterFamily::SVF;
			type = SVFType::NOTCH;
			break;
		case FilterMode::TRANSISTOR_12DB:
			family = FilterFamily::LP_LADDER;
			type = LpLadderType::LP12;
			break;
		case FilterMode::TRANSISTOR_24DB:
			family = FilterFamily::LP_LADDER;
			type = LpLadderType::LP24;
			break;
		case FilterMode::TRANSISTOR_24DB_DRIVE:
			family = FilterFamily::LP_LADDER;
			type = LpLadderType::DRIVE;
			break;
		case FilterMode::LPG:
			family = FilterFamily::LPG;
			type = 0;
			break;
		case FilterMode::SID_6581:
			family = FilterFamily::SID;
			type = SidType::SID6581;
			break;
		case FilterMode::SID_8580:
			family = FilterFamily::SID;
			type = SidType::SID8580;
			break;
		}
	}

	FilterFamily getFamily() { return family; }

	specificFilterType getType() { return type; }

	/// What the resonance knob is for this filter, where it isn't resonance: the lowpass gate's is its cell's speed
	[[nodiscard]] l10n::String getResonanceName(bool shortName = false) const {
		if (family == FilterFamily::LPG) {
			return shortName ? l10n::String::STRING_FOR_SPEED_SHORT : l10n::String::STRING_FOR_SPEED;
		}
		return l10n::String::STRING_FOR_RESONANCE;
	}

	[[nodiscard]] l10n::String getMorphName(bool shortName = false) const {

		switch (family) {
		case FilterFamily::LP_LADDER:
			return l10n::String::STRING_FOR_DRIVE;
		case FilterFamily::HP_LADDER:
			return l10n::String::STRING_FOR_FM;
		case FilterFamily::LPG: // how much of the level the cell sets: filter only -> full gate (see LpgFilter)
			return l10n::String::STRING_FOR_VCA;
		case FilterFamily::SVF:
		case FilterFamily::SID: // the mode bits' mix (SidFilter)
			return shortName ? l10n::String::STRING_FOR_MORPH_SHORT : l10n::String::STRING_FOR_MORPH;
		default:
			return l10n::String::STRING_FOR_NONE;
		};
	};

	SpecificFilter& incrementMode() {
		type = (type + 1) % numForVariant[util::to_underlying(family)];
		return *this;
	}

	FilterMode toMode() {
		int32_t baseNum = util::to_underlying(family);
		int32_t base = 0;
		for (int32_t i = 0; i < baseNum; i++) {
			int32_t famNum = numForVariant[i];
			base += famNum;
		}
		return static_cast<FilterMode>(base + type);
	}

private:
	FilterFamily family;
	specificFilterType type;
};

} // namespace deluge::dsp::filter
