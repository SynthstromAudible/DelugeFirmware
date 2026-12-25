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

#include "ui/scenes/services/effect_names.h"

#include "effects/reverb_presets.h"
#include "effects/words.h"

import deluge.ui.l10n.id;
import std.compat;

namespace deluge::ui::scenes::services {

using l10n::TextId;

TextId mod_fx_name(effects::ModFxType type) {
	switch (type) {
	case effects::ModFxType::Flanger:
		return TextId::Flanger;
	case effects::ModFxType::Phaser:
		return TextId::Phaser;
	case effects::ModFxType::Chorus:
		return TextId::Chorus;
	case effects::ModFxType::ChorusStereo:
		return TextId::StereoChorus;
	case effects::ModFxType::Dimension:
		return TextId::Dimension;
	case effects::ModFxType::Grain:
		return TextId::Grain;
	case effects::ModFxType::Warble:
		return TextId::Warble;
	case effects::ModFxType::None:
		break;
	}
	return TextId::Disabled;
}

namespace {

/// @brief A mod-FX knob's long and short names.
struct KnobNames {
	TextId long_name;  ///< The full name.
	TextId short_name; ///< The short form for popups and column labels.
};

using KnobTable = std::array<KnobNames, effects::kNumModFxParams>;

/// @brief The delay-line types' names, indexed by ModFxParam.
constexpr KnobTable kLineNames{{
    {.long_name = TextId::Depth, .short_name = TextId::DepthShort},
    {.long_name = TextId::Feedback, .short_name = TextId::FeedbackShort},
    {.long_name = TextId::Offset, .short_name = TextId::OffsetShort},
}};

/// @brief The grain's names for the same knobs, indexed by ModFxParam.
constexpr KnobTable kGrainNames{{
    {.long_name = TextId::GrainAmount, .short_name = TextId::GrainAmountShort},
    {.long_name = TextId::GrainRandomness, .short_name = TextId::GrainRandomnessShort},
    {.long_name = TextId::GrainDensity, .short_name = TextId::GrainDensityShort},
}};

/// @brief The reverb presets' names, in effects::kReverbPresets' order.
constexpr std::array<TextId, effects::kReverbPresets.size()> kReverbPresetNames{
    TextId::SmallRoomReverb, TextId::MediumRoomReverb, TextId::LargeRoomReverb};

} // namespace

TextId mod_fx_param_name(effects::ModFxType type, effects::ModFxParam param, bool short_name) {
	const auto index = static_cast<size_t>(std::to_underlying(param));
	if (index >= kLineNames.size()) {
		return TextId::None;
	}
	const KnobNames& names = (type == effects::ModFxType::Grain ? kGrainNames : kLineNames)[index];
	return short_name ? names.short_name : names.long_name;
}

TextId filter_morph_name(effects::FilterFamily family, bool short_name) {
	switch (family) {
	case effects::FilterFamily::LpLadder:
		return TextId::Drive;
	case effects::FilterFamily::HpLadder:
		return TextId::Fm;
	case effects::FilterFamily::Svf:
		return short_name ? TextId::MorphShort : TextId::Morph;
	case effects::FilterFamily::None:
		break;
	}
	return TextId::None;
}

TextId reverb_preset_name(size_t preset) {
	return kReverbPresetNames[preset % kReverbPresetNames.size()];
}

} // namespace deluge::ui::scenes::services
