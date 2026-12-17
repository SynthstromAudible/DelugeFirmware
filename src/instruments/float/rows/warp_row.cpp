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

#include "instruments/float/rows/warp_row.h"
#include "dsp/core/pack_f32.h"
#include "dsp/core/sample.h"
#include "dsp/float/warp/warp_osc.h"
#include "instruments/float/engine_row.h"
#include "instruments/float/rows/tone_codec.h"
#include "instruments/float/rows/tone_controls.h"

#include "dsp/float/envelope/envelope.h"
#include "dsp/float/osc/saw_bands.h"
#include "dsp/float/osc/tri_bands.h"
#include "dsp/float/shaping/macro_curves.h"
#include "plugin/instrument.h"
#include "plugin/types/mod_space.h"
#include "plugin/types/param.h"
#include "plugin/types/param_mapping.h"
#include "serialization/tree.h"
#include "serialization/value.h"
#include "synth/pool/bank_shapes.h"
#include "synth/pool/filter_amp_stage.h"
#include "synth/pool/shaper_stage.h"
#include "synth/pool/stage.h"
#include "synth/pool/tone.h"
#include "synth/pool/warp_voice.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>

namespace deluge::instruments::fp {

namespace {

using plugin::FloatParam;
using plugin::ParamFlag;
using plugin::ParamId;

[[nodiscard]] constexpr ParamId id_of(WarpParam p) {
	return ParamId{static_cast<uint32_t>(p)};
}

constexpr std::array<FloatParam, kWarpParamCount> kParams{{
    {.id = id_of(WarpParam::Osc1Level),
     .name = "osc1Level",
     .min = 0.f,
     .max = 1.f,
     .default_value = 0.7f,
     .space = plugin::ModSpace::Level},
    {.id = id_of(WarpParam::Osc2Level),
     .name = "osc2Level",
     .min = 0.f,
     .max = 1.f,
     .default_value = 0.f,
     .space = plugin::ModSpace::Level},
    {.id = id_of(WarpParam::NoiseLevel),
     .name = "noiseLevel",
     .min = 0.f,
     .max = 1.f,
     .default_value = 0.f,
     .space = plugin::ModSpace::Level},
    {.id = id_of(WarpParam::Osc2Transpose),
     .name = "osc2Transpose",
     .min = -48.f,
     .max = 48.f,
     .default_value = 0.f,
     .flags = plugin::ParamFlags{ParamFlag::Stepped} | ParamFlag::Centred},
    {.id = id_of(WarpParam::Slot1aDepth), .name = "slot1ADepth", .min = 0.f, .max = 1.f, .default_value = 0.f},
    {.id = id_of(WarpParam::Slot1bDepth), .name = "slot1BDepth", .min = 0.f, .max = 1.f, .default_value = 0.f},
    {.id = id_of(WarpParam::Slot2aDepth), .name = "slot2ADepth", .min = 0.f, .max = 1.f, .default_value = 0.f},
    {.id = id_of(WarpParam::Slot2bDepth), .name = "slot2BDepth", .min = 0.f, .max = 1.f, .default_value = 0.f},
    {.id = id_of(WarpParam::Slot1aWet), .name = "slot1AWet", .min = 0.f, .max = 1.f, .default_value = 1.f},
    {.id = id_of(WarpParam::Slot1bWet), .name = "slot1BWet", .min = 0.f, .max = 1.f, .default_value = 1.f},
    {.id = id_of(WarpParam::Slot2aWet), .name = "slot2AWet", .min = 0.f, .max = 1.f, .default_value = 1.f},
    {.id = id_of(WarpParam::Slot2bWet), .name = "slot2BWet", .min = 0.f, .max = 1.f, .default_value = 1.f},
    {.id = id_of(WarpParam::Cutoff),
     .name = "cutoff",
     .min = 20.f,
     .max = 20000.f,
     .default_value = 20000.f,
     .space = plugin::ModSpace::Log},
    {.id = id_of(WarpParam::Resonance), .name = "resonance", .min = 0.5f, .max = 40.f, .default_value = 0.70710678f},
    {.id = id_of(WarpParam::ShaperAmount), .name = "shaperAmount", .min = 0.f, .max = 1.f, .default_value = 0.f},
    {.id = id_of(WarpParam::LpgLevel), .name = "lpgLevel", .min = 0.f, .max = 1.f, .default_value = 1.f},
    {.id = id_of(WarpParam::LpgColour), .name = "lpgColour", .min = 0.f, .max = 1.f, .default_value = 0.5f},
    {.id = id_of(WarpParam::LpgDecay), .name = "lpgDecay", .min = 0.f, .max = 1.f, .default_value = 0.5f},
}};

template <class V>
[[nodiscard]] V at(std::span<const V> values, WarpParam p) {
	return values[static_cast<uint32_t>(p)];
}

namespace warp = dsp::fp::warp;
using synth::fp::Modulator;

/// The words a state writes for each enum value, in the enum's order.
constexpr std::array<std::string_view, 6> kShapeWords{"saw", "triangle", "sine", "pulse", "wavetable", "wavetable2d"};
constexpr std::array<std::string_view, 14> kModeWords{"off",  "fmLinear", "fmPhase",   "syncHard", "syncRatio",
                                                      "ring", "am",       "pwSqueeze", "pwAsym",   "pwHarmonic",
                                                      "fold", "drive",    "super",     "scan"};
constexpr std::array<std::string_view, 4> kModulatorWords{"otherOsc", "self", "noise", "sine"};

static_assert(static_cast<std::size_t>(warp::Shape::WAVETABLE_2D) + 1 == kShapeWords.size());
static_assert(static_cast<std::size_t>(warp::Mode::SCAN) + 1 == kModeWords.size());
static_assert(static_cast<std::size_t>(Modulator::Sine) + 1 == kModulatorWords.size());

template <class E, std::size_t N>
[[nodiscard]] serialization::Value word(const std::array<std::string_view, N>& words, E value) {
	return serialization::Value::make_text(std::string{words[static_cast<std::size_t>(value)]});
}
/// The enum value @p node names, or nullopt.
template <class E, std::size_t N>
[[nodiscard]] std::optional<E> read_word(const std::array<std::string_view, N>& words,
                                         const serialization::Value* node) {
	const std::string* text = serialization::text_of(node);
	if (text == nullptr) {
		return std::nullopt;
	}
	for (std::size_t i = 0; i < N; ++i) {
		if (*text == words[i]) {
			return static_cast<E>(i);
		}
	}
	return std::nullopt;
}

} // namespace

template <class V>
synth::fp::WarpPartControlsT<V> detail::warp_controls(std::span<const V> values,
                                                      std::span<const PartInput, dsp::fp::kLanesOf<V>> parts,
                                                      const RowContext& context) {
	synth::fp::WarpPartControlsT<V> c;
	// The warp oscillator's frequency is f0/fs at the output rate: a lane's pitch, exactly, as one part's
	for (std::size_t l = 0; l < parts.size(); ++l) {
		const float note = parts[l].on.note + parts[l].tuning;
		const float f1 = 440.f * std::exp2((note - 69.f) / 12.f) / context.sample_rate;
		const float transpose = dsp::fp::lane_of(at(values, WarpParam::Osc2Transpose), l);
		dsp::fp::put_lane(c.osc[0].frequency, l, f1);
		dsp::fp::put_lane(c.osc[1].frequency, l, f1 * std::exp2(transpose / 12.f));
	}
	for (std::size_t k = 0; k < 2; ++k) {
		for (std::size_t s = 0; s < 2; ++s) {
			const auto i = static_cast<uint32_t>((2 * k) + s);
			c.slots[k][s].depth = values[static_cast<uint32_t>(WarpParam::Slot1aDepth) + i];
			c.slots[k][s].wet = values[static_cast<uint32_t>(WarpParam::Slot1aWet) + i];
		}
	}
	c.level1 = at(values, WarpParam::Osc1Level);
	c.level2 = at(values, WarpParam::Osc2Level);
	c.noise_level = at(values, WarpParam::NoiseLevel);
	return c;
}

void WarpRow::prepare() {
	dsp::fp::build_saw_bands();
	dsp::fp::build_tri_bands();
	dsp::fp::build_macro_curves(); // the shaper's Fold, Fold2 and Table read them
}

std::span<const FloatParam> WarpRow::params() {
	return kParams;
}

WarpRow::Shared WarpRow::shared_for(const Sound& sound, std::span<const float> /*values*/,
                                    const RowContext& /*context*/) {
	return {synth::fp::warp_shared_for(sound), synth::fp::ShaperStage::Shared{.kind = sound.tone.shaper},
	        synth::fp::FilterAmpStage::Shared{.path = sound.tone.filter_amp}};
}

WarpRow::Settings WarpRow::settings_for(const Sound& /*sound*/, const dsp::fp::Program& amp,
                                        const RowContext& /*context*/) {
	return {synth::fp::NoSettings{}, synth::fp::NoSettings{},
	        synth::fp::FilterAmpStage::SettingsT{.program = dsp::fp::Envelope::coefficients({.program = amp})}};
}

serialization::Value WarpRow::encode_sound(const Sound& sound) {
	auto out = serialization::Value::make_map();
	for (std::size_t k = 0; k < 2; ++k) {
		const synth::fp::WarpOscSound& osc = sound.osc[k];
		auto o = serialization::Value::make_map();
		o.set("shape", word(kShapeWords, osc.shape));
		auto slots = serialization::Value::make_array();
		for (const synth::fp::WarpSlotSound& slot : osc.slots) {
			auto sl = serialization::Value::make_map();
			sl.set("mode", word(kModeWords, slot.mode));
			sl.set("modulator", word(kModulatorWords, slot.modulator));
			slots.append(std::move(sl));
		}
		o.set("slots", std::move(slots));
		o.set("superCount", serialization::Value::make_integer(osc.super_count));
		out.set(k == 0 ? "osc1" : "osc2", std::move(o));
	}
	out.set("noise", serialization::Value::make_integer(sound.noise ? 1 : 0));
	encode_tone(sound.tone, out);
	return out;
}

namespace {
/// Reads one oscillator's choices from @p o into @p osc, keeping what it lacks.
void decode_osc(const serialization::Value& o, synth::fp::WarpOscSound& osc) {
	if (const auto shape = read_word<warp::Shape>(kShapeWords, o.find("shape"))) {
		osc.shape = *shape;
	}
	if (const serialization::Value* slots = o.find("slots"); slots != nullptr && slots->is_array()) {
		for (std::size_t s = 0; s < std::min<std::size_t>(2, slots->items().size()); ++s) {
			const serialization::Value& sl = slots->items()[s];
			if (const auto mode = read_word<warp::Mode>(kModeWords, sl.find("mode"))) {
				osc.slots[s].mode = *mode;
			}
			if (const auto m = read_word<Modulator>(kModulatorWords, sl.find("modulator"))) {
				osc.slots[s].modulator = *m;
			}
		}
	}
	if (const auto count = serialization::int_of(o.find("superCount"))) {
		osc.super_count =
		    static_cast<uint8_t>(std::clamp<int32_t>(*count, 1, static_cast<int32_t>(warp::kSuperCopies)));
	}
}
} // namespace

bool WarpRow::decode_sound(const serialization::Value& value, Sound& sound) {
	if (!value.is_map()) {
		return false;
	}
	for (std::size_t k = 0; k < 2; ++k) {
		if (const serialization::Value* o = value.find(k == 0 ? "osc1" : "osc2"); o != nullptr && o->is_map()) {
			decode_osc(*o, sound.osc[k]);
		}
	}
	if (const auto noise = serialization::int_of(value.find("noise"))) {
		sound.noise = *noise != 0;
	}
	decode_tone(value, sound.tone);
	return true;
}

synth::fp::CostTable WarpRow::costs_for(const Sound& sound) {
	const synth::fp::CostTable voice = synth::fp::warp_costs_for(sound);
	return voice + synth::fp::tone_costs(sound.tone);
}

template <class V>
void WarpRow::controls(const Shared& shared, std::span<const V> values,
                       std::span<const PartInput, dsp::fp::kLanesOf<V>> parts, const RowContext& context,
                       BlocksT<V>& blocks) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	std::get<0>(blocks) =
	    synth::fp::WarpStage::block(std::get<0>(shared), detail::warp_controls<V>(values, parts, context));
	const auto id = [](WarpParam p) { return static_cast<uint32_t>(p); };
	tone_controls<V>(std::get<2>(shared).path,
	                 {.cutoff = id(WarpParam::Cutoff),
	                  .resonance = id(WarpParam::Resonance),
	                  .shaper_amount = id(WarpParam::ShaperAmount),
	                  .lpg_level = id(WarpParam::LpgLevel),
	                  .lpg_colour = id(WarpParam::LpgColour),
	                  .lpg_decay = id(WarpParam::LpgDecay)},
	                 values, parts, context, std::get<1>(blocks), std::get<2>(blocks));
}

// The bank widths the pool renders: one part, Poly2, Poly4
template synth::fp::WarpPartControlsT<dsp::f32>
detail::warp_controls<dsp::f32>(std::span<const dsp::f32>, std::span<const PartInput, 1>, const RowContext&);
template synth::fp::WarpPartControlsT<dsp::Pack<dsp::f32, 2>>
detail::warp_controls<dsp::Pack<dsp::f32, 2>>(std::span<const dsp::Pack<dsp::f32, 2>>, std::span<const PartInput, 2>,
                                              const RowContext&);
template synth::fp::WarpPartControlsT<dsp::Pack<dsp::f32, 4>>
detail::warp_controls<dsp::Pack<dsp::f32, 4>>(std::span<const dsp::Pack<dsp::f32, 4>>, std::span<const PartInput, 4>,
                                              const RowContext&);
template void WarpRow::controls<dsp::f32>(const Shared&, std::span<const dsp::f32>, std::span<const PartInput, 1>,
                                          const RowContext&, BlocksT<dsp::f32>&);
template void WarpRow::controls<dsp::Pack<dsp::f32, 2>>(const Shared&, std::span<const dsp::Pack<dsp::f32, 2>>,
                                                        std::span<const PartInput, 2>, const RowContext&,
                                                        BlocksT<dsp::Pack<dsp::f32, 2>>&);
template void WarpRow::controls<dsp::Pack<dsp::f32, 4>>(const Shared&, std::span<const dsp::Pack<dsp::f32, 4>>,
                                                        std::span<const PartInput, 4>, const RowContext&,
                                                        BlocksT<dsp::Pack<dsp::f32, 4>>&);

} // namespace deluge::instruments::fp
