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
#include "instruments/float/rows/resonator_row.h"
#include "instruments/float/engine_row.h"
#include "instruments/float/rows/tone_codec.h"
#include "instruments/float/rows/tone_controls.h"

#include "plugin/instrument.h"
#include "plugin/types/mod_space.h"
#include "plugin/types/param.h"
#include "plugin/types/param_mapping.h"
#include "serialization/tree.h"
#include "serialization/value.h"
import deluge.instruments.modern.audio.pool;

import std.compat;
import deluge.dsp.core;
import deluge.dsp.vector;
import deluge.dsp.fp.shaping;
import deluge.dsp.fp.envelope;

namespace deluge::instruments::fp {

namespace {

using instruments::modern::audio::pool::ExciterKind;
using instruments::modern::audio::pool::ResonatorKind;
using plugin::FloatParam;
using plugin::ModSpace;
using plugin::ParamFlag;
using plugin::ParamId;

/// The words a state writes for each kind, in the enum's order.
constexpr std::array<std::string_view, 4> kExciterWords{"noise", "mallet", "grains", "bow"};
constexpr std::array<std::string_view, 4> kResonatorWords{"string", "modal", "bowed", "body"};
static_assert(static_cast<std::size_t>(ExciterKind::Bow) + 1 == kExciterWords.size());
/// The names each kind shows, in the enum's order; the 7-segment display's, when the device UI comes: NOIS, MALL, GRAN,
/// BOW; STRG, MODL, BOWD, BODY (a name cut to four letters would read BOWE).
constexpr std::array<std::string_view, 4> kExciterNames{"Noise", "Mallet", "Grains", "Bow"};
constexpr std::array<std::string_view, 4> kResonatorNames{"String", "Modal", "Bowed", "Body"};
static_assert(kExciterNames.size() == kExciterWords.size() && kResonatorNames.size() == kResonatorWords.size());
constexpr plugin::ParamFlags kSetting = plugin::ParamFlags{ParamFlag::Stepped} | ParamFlag::Enum | ParamFlag::Setting;
static_assert(static_cast<std::size_t>(ResonatorKind::Body) + 1 == kResonatorWords.size());

/// The kind @p words names at @p key of @p map: nullopt for a missing key (kept), false through @p ok for an unknown
/// word.
template <class E, std::size_t N>
[[nodiscard]] std::optional<E> read_kind(const serialization::Value& map, std::string_view key,
                                         const std::array<std::string_view, N>& words, bool& ok) {
	const serialization::Value* node = map.find(std::string{key});
	if (node == nullptr) {
		return std::nullopt;
	}
	const std::string* text = serialization::text_of(node);
	for (std::size_t i = 0; text != nullptr && i < N; ++i) {
		if (*text == words[i]) {
			return static_cast<E>(i);
		}
	}
	ok = false;
	return std::nullopt;
}

constexpr std::array<FloatParam, kResonatorParamCount> kParams{{
    {.id = ParamId{kResonatorExciterLevel}, .name = "exciterLevel", .default_value = 0.8f},
    {.id = ParamId{kResonatorExciterShape}, .name = "exciterShape", .default_value = 0.5f},
    {.id = ParamId{kResonatorDecay},
	 .name = "decay",
	 .min = 0.05f,
	 .max = 30.f,
	 .default_value = 2.f,
	 .space = ModSpace::Log},
    {.id = ParamId{kResonatorBrightness}, .name = "brightness", .default_value = 0.5f},
    {.id = ParamId{kResonatorPosition}, .name = "position", .default_value = 0.3f},
    {.id = ParamId{kResonatorStructure}, .name = "structure", .default_value = 0.4f}, // Modal: marimba
    {.id = ParamId{kResonatorCharacter}, .name = "character", .default_value = 0.5f},
    {.id = ParamId{kResonatorReleaseDamping}, .name = "releaseDamping", .default_value = 0.5f},
    {.id = ParamId{kResonatorCutoff},
	 .name = "cutoff",
	 .min = 20.f,
	 .max = 20000.f,
	 .default_value = 20000.f,
	 .space = ModSpace::Log},
    {.id = ParamId{kResonatorResonance}, .name = "resonance", .min = 0.5f, .max = 40.f, .default_value = 0.70710678f},
    {.id = ParamId{kResonatorShaperAmount}, .name = "shaperAmount", .default_value = 0.f},
    {.id = ParamId{kResonatorLpgLevel}, .name = "lpgLevel", .default_value = 1.f},
    {.id = ParamId{kResonatorLpgColour}, .name = "lpgColour", .default_value = 0.5f},
    {.id = ParamId{kResonatorLpgDecay}, .name = "lpgDecay", .default_value = 0.5f},
    {.id = ParamId{kResonatorExciter},
	 .name = "exciter",
	 .max = static_cast<float>(kExciterNames.size() - 1),
	 .flags = kSetting,
	 .choices = kExciterNames},
    {.id = ParamId{kResonatorResonator},
	 .name = "resonator",
	 .max = static_cast<float>(kResonatorNames.size() - 1),
	 .flags = kSetting,
	 .choices = kResonatorNames},
}};

/// @return @p value as a step of @p count kinds: rounded, held to [0, count − 1].
[[nodiscard]] std::size_t step_of(float value, std::size_t count) {
	return static_cast<std::size_t>(std::clamp(std::round(value), 0.f, static_cast<float>(count - 1)));
}

} // namespace

void ResonatorRow::prepare() {
	dsp::fp::build_macro_curves(); // the shaper's FOLD, FOLD_2 and TABLE read them
}

std::span<const FloatParam> ResonatorRow::params() {
	return kParams;
}

ResonatorRow::Shared ResonatorRow::shared_for(const Sound& sound, std::span<const float> /*values*/,
                                              const RowContext& /*context*/) {
	return {instruments::modern::audio::pool::ResonatorStage::Shared{},
	        instruments::modern::audio::pool::ShaperStage::Shared{.kind = sound.tone.shaper},
	        instruments::modern::audio::pool::FilterAmpStage::Shared{.path = sound.tone.filter_amp}};
}

ResonatorRow::Settings ResonatorRow::settings_for(const Sound& sound, const dsp::fp::Program& amp,
                                                  const RowContext& /*context*/) {
	return {instruments::modern::audio::pool::ResonatorStage::SettingsT{.exciter = sound.exciter,
	                                                                    .resonator = sound.resonator},
	        instruments::modern::audio::pool::NoSettings{},
	        instruments::modern::audio::pool::FilterAmpStage::SettingsT{
	            .program = dsp::fp::Envelope::coefficients({.program = amp})}};
}

bool ResonatorRow::set_setting(Sound& sound, ParamId id, float value) {
	const Sound before = sound;
	if (id.value == kResonatorExciter) {
		sound.exciter = static_cast<ExciterKind>(step_of(value, kExciterNames.size()));
	}
	else if (id.value == kResonatorResonator) {
		sound.resonator = static_cast<ResonatorKind>(step_of(value, kResonatorNames.size()));
	}
	return sound.exciter != before.exciter || sound.resonator != before.resonator;
}

float ResonatorRow::setting_value(const Sound& sound, ParamId id) {
	if (id.value == kResonatorExciter) {
		return static_cast<float>(sound.exciter);
	}
	if (id.value == kResonatorResonator) {
		return static_cast<float>(sound.resonator);
	}
	return 0.f;
}

instruments::modern::audio::pool::CostTable ResonatorRow::costs_for(const Sound& sound) {
	const instruments::modern::audio::pool::CostTable* resonator = &instruments::modern::audio::pool::kResonatorCosts;
	if (sound.resonator == ResonatorKind::Modal) {
		resonator = &instruments::modern::audio::pool::kResonatorModalCosts;
	}
	else if (sound.resonator == ResonatorKind::Bowed) {
		resonator = &instruments::modern::audio::pool::kResonatorBowedCosts;
	}
	else if (sound.resonator == ResonatorKind::Body) {
		resonator = &instruments::modern::audio::pool::kResonatorBodyCosts;
	}
	return *resonator + instruments::modern::audio::pool::tone_costs(sound.tone);
}

serialization::Value ResonatorRow::encode_sound(const Sound& sound) {
	auto out = serialization::Value::make_map();
	out.set("exciter",
	        serialization::Value::make_text(std::string{kExciterWords[static_cast<std::size_t>(sound.exciter)]}));
	out.set("resonator",
	        serialization::Value::make_text(std::string{kResonatorWords[static_cast<std::size_t>(sound.resonator)]}));
	encode_tone(sound.tone, out);
	return out;
}

bool ResonatorRow::decode_sound(const serialization::Value& value, Sound& sound) {
	if (!value.is_map()) {
		return false;
	}
	bool ok = true;
	const auto exciter = read_kind<ExciterKind>(value, "exciter", kExciterWords, ok);
	const auto resonator = read_kind<ResonatorKind>(value, "resonator", kResonatorWords, ok);
	if (!ok) {
		return false;
	}
	sound.exciter = exciter.value_or(sound.exciter);
	sound.resonator = resonator.value_or(sound.resonator);
	decode_tone(value, sound.tone);
	return true;
}

template <class V>
void ResonatorRow::controls(const Shared& shared, std::span<const V> values,
                            std::span<const PartInput, dsp::kLanesOf<V>> parts, const RowContext& context,
                            BlocksT<V>& blocks) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	auto& source = std::get<0>(blocks);
	for (std::size_t l = 0; l < parts.size(); ++l) {
		const float note = parts[l].on.note + parts[l].tuning;
		dsp::put_lane(source.frequency, l, 440.f * std::exp2((note - 69.f) / 12.f) / context.sample_rate);
	}
	source.exciter_shape = values[kResonatorExciterShape]; // each part's kind reads it (ResonatorStage::exciter_scale)
	source.decay = values[kResonatorDecay] * V{context.sample_rate}; // seconds to samples: each part's gain from it
	source.position = values[kResonatorPosition];
	source.structure = values[kResonatorStructure];
	source.character = values[kResonatorCharacter];
	source.brightness = values[kResonatorBrightness]; // each kind reads it: the string's damping, the modes' tilt
	source.release_damping = values[kResonatorReleaseDamping];
	source.exciter_level = values[kResonatorExciterLevel];
	tone_controls<V>(std::get<2>(shared).path,
	                 {.cutoff = kResonatorCutoff,
	                  .resonance = kResonatorResonance,
	                  .shaper_amount = kResonatorShaperAmount,
	                  .lpg_level = kResonatorLpgLevel,
	                  .lpg_colour = kResonatorLpgColour,
	                  .lpg_decay = kResonatorLpgDecay},
	                 values, parts, context, std::get<1>(blocks), std::get<2>(blocks));
}

// The bank widths the pool renders: one part, Poly2, Poly4
template void ResonatorRow::controls<dsp::f32>(const Shared&, std::span<const dsp::f32>, std::span<const PartInput, 1>,
                                               const RowContext&, Blocks&);
template void ResonatorRow::controls<dsp::Pack<dsp::f32, 2>>(const Shared&, std::span<const dsp::Pack<dsp::f32, 2>>,
                                                             std::span<const PartInput, 2>, const RowContext&,
                                                             BlocksT<dsp::Pack<dsp::f32, 2>>&);
template void ResonatorRow::controls<dsp::Pack<dsp::f32, 4>>(const Shared&, std::span<const dsp::Pack<dsp::f32, 4>>,
                                                             std::span<const PartInput, 4>, const RowContext&,
                                                             BlocksT<dsp::Pack<dsp::f32, 4>>&);

} // namespace deluge::instruments::fp
