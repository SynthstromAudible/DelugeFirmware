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

module;

#include "plugin/types/float_param.h"
#include "plugin/types/mod_space.h"
#include "plugin/types/param.h"
#include "plugin/types/param_mapping.h"

module deluge.instruments.modern.audio.rows;

import std.compat;
import deluge.dsp.core;
import deluge.dsp.vector;
import deluge.dsp.fp.osc;
import deluge.dsp.fp.shaping;
import deluge.dsp.fp.envelope;
import deluge.dsp.fp.warp;
import deluge.instruments.modern.audio.pool;

namespace deluge::instruments::modern::audio::rows {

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

} // namespace

template <class V>
pool::WarpPartControlsT<V> detail::warp_controls(std::span<const V> values,
                                                 std::span<const PartInput, dsp::kLanesOf<V>> parts,
                                                 const RowContext& context) {
	pool::WarpPartControlsT<V> c;
	// The warp oscillator's frequency is f0/fs at the output rate: a lane's pitch, exactly, as one part's
	for (std::size_t l = 0; l < parts.size(); ++l) {
		const float note = parts[l].on.note + parts[l].tuning;
		const float f1 = 440.f * std::exp2((note - 69.f) / 12.f) / context.sample_rate;
		const float transpose = dsp::lane_of(at(values, WarpParam::Osc2Transpose), l);
		dsp::put_lane(c.osc[0].frequency, l, f1);
		dsp::put_lane(c.osc[1].frequency, l, f1 * std::exp2(transpose / 12.f));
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
	return {pool::warp_shared_for(sound), pool::ShaperStage::Shared{.kind = sound.tone.shaper},
	        pool::FilterAmpStage::Shared{.path = sound.tone.filter_amp}};
}

WarpRow::Settings WarpRow::settings_for(const Sound& /*sound*/, const dsp::fp::Program& amp,
                                        const RowContext& /*context*/) {
	return {pool::NoSettings{}, pool::NoSettings{},
	        pool::FilterAmpStage::SettingsT{.program = dsp::fp::Envelope::coefficients({.program = amp})}};
}

pool::CostTable WarpRow::costs_for(const Sound& sound) {
	const pool::CostTable voice = pool::warp_costs_for(sound);
	return voice + pool::tone_costs(sound.tone);
}

template <class V>
void WarpRow::controls(const Shared& shared, std::span<const V> values,
                       std::span<const PartInput, dsp::kLanesOf<V>> parts, const RowContext& context,
                       BlocksT<V>& blocks) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	std::get<0>(blocks) = pool::WarpStage::block(std::get<0>(shared), detail::warp_controls<V>(values, parts, context));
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
template pool::WarpPartControlsT<dsp::f32>
detail::warp_controls<dsp::f32>(std::span<const dsp::f32>, std::span<const PartInput, 1>, const RowContext&);
template pool::WarpPartControlsT<dsp::Pack<dsp::f32, 2>>
detail::warp_controls<dsp::Pack<dsp::f32, 2>>(std::span<const dsp::Pack<dsp::f32, 2>>, std::span<const PartInput, 2>,
                                              const RowContext&);
template pool::WarpPartControlsT<dsp::Pack<dsp::f32, 4>>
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

} // namespace deluge::instruments::modern::audio::rows
