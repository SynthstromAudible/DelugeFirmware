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

// Every effect word names the text it showed before `effect_names` moved into the scenes' services.

#include "ui/scenes/services/effect_names.h"

#include "effects/reverb_presets.h"
#include "effects/words.h"

#include "cppspec.hpp"
#include "support/spec_main.h"

import deluge.ui.l10n;
import std.compat;

using deluge::effects::FilterFamily;
using deluge::effects::ModFxParam;
using deluge::effects::ModFxType;
namespace services = deluge::ui::scenes::services;

namespace {

/// @brief A mod-FX type's name.
struct FxText {
	ModFxType type;
	std::string_view text;
};

/// @brief A mod-FX knob's long and short names under a type.
struct KnobText {
	ModFxType type;
	ModFxParam param;
	std::string_view long_text;
	std::string_view short_text;
};

/// @brief A filter family's morph knob's long and short names.
struct MorphText {
	FilterFamily family;
	std::string_view long_text;
	std::string_view short_text;
};

constexpr std::array kFxTexts{
    FxText{ModFxType::None, "Disabled"},
    FxText{ModFxType::Flanger, "Flanger"},
    FxText{ModFxType::Chorus, "Chorus"},
    FxText{ModFxType::Phaser, "Phaser"},
    FxText{ModFxType::ChorusStereo, "Stereo Chorus"},
    FxText{ModFxType::Warble, "Warble"},
    FxText{ModFxType::Dimension, "Dimension"},
    FxText{ModFxType::Grain, "Grain"},
};

constexpr std::array kKnobTexts{
    KnobText{ModFxType::None, ModFxParam::Depth, "Depth", "DPTH"},
    KnobText{ModFxType::None, ModFxParam::Feedback, "Feedback", "FDBK"},
    KnobText{ModFxType::None, ModFxParam::Offset, "Offset", "OFST"},
    KnobText{ModFxType::Flanger, ModFxParam::Depth, "Depth", "DPTH"},
    KnobText{ModFxType::Flanger, ModFxParam::Feedback, "Feedback", "FDBK"},
    KnobText{ModFxType::Flanger, ModFxParam::Offset, "Offset", "OFST"},
    KnobText{ModFxType::Chorus, ModFxParam::Depth, "Depth", "DPTH"},
    KnobText{ModFxType::Chorus, ModFxParam::Feedback, "Feedback", "FDBK"},
    KnobText{ModFxType::Chorus, ModFxParam::Offset, "Offset", "OFST"},
    KnobText{ModFxType::Phaser, ModFxParam::Depth, "Depth", "DPTH"},
    KnobText{ModFxType::Phaser, ModFxParam::Feedback, "Feedback", "FDBK"},
    KnobText{ModFxType::Phaser, ModFxParam::Offset, "Offset", "OFST"},
    KnobText{ModFxType::ChorusStereo, ModFxParam::Depth, "Depth", "DPTH"},
    KnobText{ModFxType::ChorusStereo, ModFxParam::Feedback, "Feedback", "FDBK"},
    KnobText{ModFxType::ChorusStereo, ModFxParam::Offset, "Offset", "OFST"},
    KnobText{ModFxType::Warble, ModFxParam::Depth, "Depth", "DPTH"},
    KnobText{ModFxType::Warble, ModFxParam::Feedback, "Feedback", "FDBK"},
    KnobText{ModFxType::Warble, ModFxParam::Offset, "Offset", "OFST"},
    KnobText{ModFxType::Dimension, ModFxParam::Depth, "Depth", "DPTH"},
    KnobText{ModFxType::Dimension, ModFxParam::Feedback, "Feedback", "FDBK"},
    KnobText{ModFxType::Dimension, ModFxParam::Offset, "Offset", "OFST"},
    KnobText{ModFxType::Grain, ModFxParam::Depth, "Grain Mix", "Mix"},
    KnobText{ModFxType::Grain, ModFxParam::Feedback, "Pitch Spread", "Spread"},
    KnobText{ModFxType::Grain, ModFxParam::Offset, "Grain Density", "Density"},
};

constexpr std::array kMorphTexts{
    MorphText{FilterFamily::LpLadder, "Drive", "Drive"},
    MorphText{FilterFamily::Svf, "Morph", "Mrph"},
    MorphText{FilterFamily::HpLadder, "Fm", "Fm"},
    MorphText{FilterFamily::None, "None", "None"},
};

constexpr std::array<std::string_view, 3> kReverbTexts{"Small room reverb", "Medium room reverb", "Large room reverb"};

// One golden text per value: a type, knob, family or preset added without its text fails here.
static_assert(kFxTexts.size() == static_cast<size_t>(deluge::effects::kNumModFxTypes));
static_assert(kKnobTexts.size()
              == static_cast<size_t>(deluge::effects::kNumModFxTypes * deluge::effects::kNumModFxParams));
static_assert(kMorphTexts.size() == std::to_underlying(FilterFamily::None) + 1);
static_assert(kReverbTexts.size() == deluge::effects::kReverbPresets.size());

/// @brief @p id's text in the locale in use.
std::string text_of(deluge::ui::l10n::TextId id) {
	return std::string{deluge::ui::l10n::text(id)};
}

} // namespace

// clang-format off
describe effect_name_texts("services' effect names", ${
	it("names every mod-FX type as before", _ {
		for (const FxText& entry : kFxTexts) {
			expect(text_of(services::mod_fx_name(entry.type))).to_equal(std::string{entry.text});
		}
	});
	it("names every mod-FX knob under every type as before, long and short", _ {
		for (const KnobText& entry : kKnobTexts) {
			expect(text_of(services::mod_fx_param_name(entry.type, entry.param, false))).to_equal(std::string{entry.long_text});
			expect(text_of(services::mod_fx_param_name(entry.type, entry.param, true))).to_equal(std::string{entry.short_text});
		}
	});
	it("names a mod-FX knob past the last None under every type, long and short", _ {
		for (int32_t type = 0; type < deluge::effects::kNumModFxTypes; ++type) {
			for (int32_t param = deluge::effects::kNumModFxParams; param <= 0xFF; ++param) {
				const auto fx = static_cast<ModFxType>(type);
				const auto knob = static_cast<ModFxParam>(param);
				expect(text_of(services::mod_fx_param_name(fx, knob, false))).to_equal(std::string{"None"});
				expect(text_of(services::mod_fx_param_name(fx, knob, true))).to_equal(std::string{"None"});
			}
		}
	});
	it("names every filter family's morph knob as before, long and short", _ {
		for (const MorphText& entry : kMorphTexts) {
			expect(text_of(services::filter_morph_name(entry.family, false))).to_equal(std::string{entry.long_text});
			expect(text_of(services::filter_morph_name(entry.family, true))).to_equal(std::string{entry.short_text});
		}
	});
	it("names every reverb preset as before, wrapping past the last", _ {
		for (size_t preset = 0; preset < 2 * kReverbTexts.size(); ++preset) {
			expect(text_of(services::reverb_preset_name(preset))).to_equal(std::string{kReverbTexts[preset % kReverbTexts.size()]});
		}
	});
});
// clang-format on

DELUGE_SPEC(effect_name_texts_spec, effect_name_texts)
