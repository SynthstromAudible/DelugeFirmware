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

#include "dsp/float/envelope/envelope.h"
#include "dsp/float/osc/saw_bands.h"
#include "dsp/float/osc/tri_bands.h"
#include "plugin/types/param_mapping.h"
#include "serialization/tree.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <optional>
#include <string>
#include <string_view>

namespace deluge::instruments::fp {

namespace {

using plugin::FloatParam;
using plugin::ParamFlag;
using plugin::ParamId;

[[nodiscard]] constexpr ParamId id_of(WarpParam p) {
	return ParamId{static_cast<uint32_t>(p)};
}

constexpr std::array<FloatParam, kWarpParamCount> kParams{{
    {.id = id_of(WarpParam::OSC1_LEVEL),
     .name = "osc1Level",
     .min = 0.f,
     .max = 1.f,
     .default_value = 0.7f,
     .space = plugin::ModSpace::LEVEL},
    {.id = id_of(WarpParam::OSC2_LEVEL),
     .name = "osc2Level",
     .min = 0.f,
     .max = 1.f,
     .default_value = 0.f,
     .space = plugin::ModSpace::LEVEL},
    {.id = id_of(WarpParam::NOISE_LEVEL),
     .name = "noiseLevel",
     .min = 0.f,
     .max = 1.f,
     .default_value = 0.f,
     .space = plugin::ModSpace::LEVEL},
    {.id = id_of(WarpParam::OSC2_TRANSPOSE),
     .name = "osc2Transpose",
     .min = -48.f,
     .max = 48.f,
     .default_value = 0.f,
     .flags = plugin::ParamFlags{ParamFlag::STEPPED} | ParamFlag::CENTRED},
    {.id = id_of(WarpParam::SLOT1A_DEPTH), .name = "slot1ADepth", .min = 0.f, .max = 1.f, .default_value = 0.f},
    {.id = id_of(WarpParam::SLOT1B_DEPTH), .name = "slot1BDepth", .min = 0.f, .max = 1.f, .default_value = 0.f},
    {.id = id_of(WarpParam::SLOT2A_DEPTH), .name = "slot2ADepth", .min = 0.f, .max = 1.f, .default_value = 0.f},
    {.id = id_of(WarpParam::SLOT2B_DEPTH), .name = "slot2BDepth", .min = 0.f, .max = 1.f, .default_value = 0.f},
    {.id = id_of(WarpParam::SLOT1A_WET), .name = "slot1AWet", .min = 0.f, .max = 1.f, .default_value = 1.f},
    {.id = id_of(WarpParam::SLOT1B_WET), .name = "slot1BWet", .min = 0.f, .max = 1.f, .default_value = 1.f},
    {.id = id_of(WarpParam::SLOT2A_WET), .name = "slot2AWet", .min = 0.f, .max = 1.f, .default_value = 1.f},
    {.id = id_of(WarpParam::SLOT2B_WET), .name = "slot2BWet", .min = 0.f, .max = 1.f, .default_value = 1.f},
    {.id = id_of(WarpParam::CUTOFF),
     .name = "cutoff",
     .min = 20.f,
     .max = 20000.f,
     .default_value = 20000.f,
     .space = plugin::ModSpace::LOG},
    {.id = id_of(WarpParam::RESONANCE), .name = "resonance", .min = 0.5f, .max = 40.f, .default_value = 0.70710678f},
    {.id = id_of(WarpParam::ATTACK),
     .name = "attack",
     .min = 0.0005f,
     .max = 10.f,
     .default_value = 0.002f,
     .flags = plugin::ParamFlag::NO_MODULATION,
     .space = plugin::ModSpace::LOG},
    {.id = id_of(WarpParam::DECAY),
     .name = "decay",
     .min = 0.0005f,
     .max = 10.f,
     .default_value = 0.3f,
     .flags = plugin::ParamFlag::NO_MODULATION,
     .space = plugin::ModSpace::LOG},
    {.id = id_of(WarpParam::SUSTAIN),
     .name = "sustain",
     .min = 0.f,
     .max = 1.f,
     .default_value = 1.f,
     .flags = plugin::ParamFlag::NO_MODULATION,
     .space = plugin::ModSpace::LEVEL},
    {.id = id_of(WarpParam::RELEASE),
     .name = "release",
     .min = 0.0005f,
     .max = 10.f,
     .default_value = 0.1f,
     .flags = plugin::ParamFlag::NO_MODULATION,
     .space = plugin::ModSpace::LOG},
}};

[[nodiscard]] float at(std::span<const float> values, WarpParam p) {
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
static_assert(static_cast<std::size_t>(Modulator::SINE) + 1 == kModulatorWords.size());

template <class E, std::size_t N>
[[nodiscard]] serialization::Value word(const std::array<std::string_view, N>& words, E value) {
	return serialization::Value::makeScalar(std::string{words[static_cast<std::size_t>(value)]});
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

synth::fp::WarpPartControls detail::warp_controls(std::span<const float> values, const PartInput& part,
                                                  const RowContext& context) {
	// The warp oscillator's frequency is f0/fs at the output rate.
	const float note = part.on.note + part.tuning;
	const float f1 = 440.f * std::exp2((note - 69.f) / 12.f) / context.sample_rate;
	const float f2 = f1 * std::exp2(at(values, WarpParam::OSC2_TRANSPOSE) / 12.f);
	synth::fp::WarpPartControls c;
	c.osc = {dsp::fp::warp::OscSettings{.frequency = f1}, dsp::fp::warp::OscSettings{.frequency = f2}};
	for (std::size_t k = 0; k < 2; ++k) {
		for (std::size_t s = 0; s < 2; ++s) {
			const auto i = static_cast<uint32_t>((2 * k) + s);
			c.slots[k][s].depth = values[static_cast<uint32_t>(WarpParam::SLOT1A_DEPTH) + i];
			c.slots[k][s].wet = values[static_cast<uint32_t>(WarpParam::SLOT1A_WET) + i];
		}
	}
	c.level1 = at(values, WarpParam::OSC1_LEVEL);
	c.level2 = at(values, WarpParam::OSC2_LEVEL);
	c.noise_level = at(values, WarpParam::NOISE_LEVEL);
	return c;
}

void WarpRow::prepare() {
	dsp::fp::build_saw_bands();
	dsp::fp::build_tri_bands();
}

std::span<const FloatParam> WarpRow::params() {
	return kParams;
}

WarpRow::Shared WarpRow::shared_for(const Sound& sound, std::span<const float> /*values*/,
                                    const RowContext& /*context*/) {
	return {synth::fp::warp_shared_for(sound), synth::fp::SvfStage::Shared{}, synth::fp::AmpStage::Shared{}};
}

WarpRow::Settings WarpRow::settings_for(std::span<const float> values, const RowContext& context) {
	const float rate = context.sample_rate;
	const dsp::fp::Program program =
	    dsp::fp::adsr(at(values, WarpParam::ATTACK) * rate, at(values, WarpParam::DECAY) * rate,
	                  at(values, WarpParam::SUSTAIN), at(values, WarpParam::RELEASE) * rate, {});
	return {synth::fp::NoSettings{}, synth::fp::NoSettings{},
	        synth::fp::AmpStage::SettingsT{.program = dsp::fp::Envelope::coefficients({.program = program})}};
}

serialization::Value WarpRow::encode_sound(const Sound& sound) {
	auto out = serialization::Value::makeMap();
	for (std::size_t k = 0; k < 2; ++k) {
		const synth::fp::WarpOscSound& osc = sound.osc[k];
		auto o = serialization::Value::makeMap();
		o.set("shape", word(kShapeWords, osc.shape));
		auto slots = serialization::Value::makeArray();
		for (const synth::fp::WarpSlotSound& slot : osc.slots) {
			auto sl = serialization::Value::makeMap();
			sl.set("mode", word(kModeWords, slot.mode));
			sl.set("modulator", word(kModulatorWords, slot.modulator));
			slots.append(std::move(sl));
		}
		o.set("slots", std::move(slots));
		o.set("superCount", serialization::Value::makeNumber(osc.super_count));
		out.set(k == 0 ? "osc1" : "osc2", std::move(o));
	}
	out.set("noise", serialization::Value::makeNumber(sound.noise ? 1 : 0));
	return out;
}

namespace {
/// Reads one oscillator's choices from @p o into @p osc, keeping what it lacks.
void decode_osc(const serialization::Value& o, synth::fp::WarpOscSound& osc) {
	if (const auto shape = read_word<warp::Shape>(kShapeWords, o.find("shape"))) {
		osc.shape = *shape;
	}
	if (const serialization::Value* slots = o.find("slots"); slots != nullptr && slots->isArray()) {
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
	if (!value.isMap()) {
		return false;
	}
	for (std::size_t k = 0; k < 2; ++k) {
		if (const serialization::Value* o = value.find(k == 0 ? "osc1" : "osc2"); o != nullptr && o->isMap()) {
			decode_osc(*o, sound.osc[k]);
		}
	}
	if (const auto noise = serialization::int_of(value.find("noise"))) {
		sound.noise = *noise != 0;
	}
	return true;
}

synth::fp::CostTable WarpRow::costs_for(const Sound& sound) {
	return synth::fp::warp_costs_for(sound);
}

void WarpRow::controls(const Shared& shared, std::span<const float> values, const PartInput& part,
                       const RowContext& context, Blocks& blocks) {
	std::get<0>(blocks) =
	    synth::fp::WarpStage::block(std::get<0>(shared), detail::warp_controls(values, part, context));
	std::get<1>(blocks) = synth::fp::SvfStage::block(
	    {.cutoff = at(values, WarpParam::CUTOFF) / context.sample_rate, .q = at(values, WarpParam::RESONANCE)});
	std::get<2>(blocks).gain = 1.f; // velocity reaches the level by the layer's mod matrix (its default cable)
}

} // namespace deluge::instruments::fp
