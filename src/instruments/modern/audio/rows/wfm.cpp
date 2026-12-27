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

module deluge.instruments.modern.audio.rows;

import std.compat;
import deluge.dsp.core;
import deluge.dsp.vector;
import deluge.dsp.fp.osc;
import deluge.dsp.fp.shaping;
import deluge.dsp.fp.envelope;
import deluge.instruments.modern.audio.pool;

namespace deluge::instruments::modern::audio::rows {

namespace {

using plugin::FloatParam;
using plugin::ModSpace;
using plugin::ParamId;
using pool::kWfmOps;

constexpr std::size_t kNameLength = 16; ///< The longest name ("position6to6", "op6FixedHz") and its terminator.
using Name = std::array<char, kNameLength>;

/// @p text as a Name, with @p a and @p b (digits 1–6) put in place of '#' and '%'.
[[nodiscard]] constexpr Name name_of(std::string_view text, std::size_t a = 0, std::size_t b = 0) {
	Name n{};
	for (std::size_t i = 0; i < text.size() && i + 1 < kNameLength; ++i) {
		const char c = text[i];
		if (c == '#') {
			n[i] = static_cast<char>('1' + a);
		}
		else if (c == '%') {
			n[i] = static_cast<char>('1' + b);
		}
		else {
			n[i] = c;
		}
	}
	return n;
}

constexpr std::array<std::string_view, kWfmOpParams> kOpWords{"op#Coarse",   "op#Fine",    "op#FixedHz", "op#Detune",
                                                              "op#Position", "op#Output",  "op#Mod",     "op#Attack",
                                                              "op#Decay",    "op#Sustain", "op#Release"};

/// Every param's name, by id: the storage the params' string_views point into.
constexpr std::array<Name, kWfmParamCount> kNames = [] {
	std::array<Name, kWfmParamCount> names{};
	for (std::size_t k = 0; k < kWfmOps; ++k) {
		for (std::size_t p = 0; p < kWfmOpParams; ++p) {
			names[(k * kWfmOpParams) + p] = name_of(kOpWords[p], k);
		}
	}
	for (std::size_t j = 0; j < kWfmOps; ++j) {
		for (std::size_t i = 0; i < kWfmOps; ++i) {
			names[kWfmPhaseDepthBase + (j * kWfmOps) + i] = name_of("phase#to%", j, i);
			names[kWfmPositionDepthBase + (j * kWfmOps) + i] = name_of("position#to%", j, i);
		}
	}
	names[kWfmCutoff] = name_of("cutoff");
	names[kWfmResonance] = name_of("resonance");
	names[kWfmShaperAmount] = name_of("shaperAmount");
	names[kWfmLpgLevel] = name_of("lpgLevel");
	names[kWfmLpgColour] = name_of("lpgColour");
	names[kWfmLpgDecay] = name_of("lpgDecay");
	return names;
}();

/// An operator param's range, default (operator @p k 's: the first heard, every one sending) and mod space.
[[nodiscard]] constexpr FloatParam op_param(std::size_t k, WfmOpParam p) {
	const FloatParam base{.id = ParamId{wfm_op_param(k, p)},
	                      .name = std::string_view{kNames[wfm_op_param(k, p)].data()}};
	FloatParam f = base;
	switch (p) {
	case WfmOpParam::Coarse:
		f.min = 0.5f;
		f.max = 32.f;
		f.default_value = 1.f;
		break;
	case WfmOpParam::Fine:
		f.min = -1.f;
		f.max = 1.f;
		break;
	case WfmOpParam::FixedHz:
		f.min = 1.f;
		f.max = 10000.f;
		f.default_value = 440.f;
		f.space = ModSpace::Log;
		break;
	case WfmOpParam::Detune:
		f.min = -50.f;
		f.max = 50.f;
		break;
	case WfmOpParam::Position:
		break;
	case WfmOpParam::Output:
		f.default_value = k == 0 ? 1.f : 0.f;
		f.space = ModSpace::Level;
		break;
	case WfmOpParam::Mod:
		f.default_value = 1.f;
		f.space = ModSpace::Level;
		break;
	case WfmOpParam::Attack:
		f.min = 0.0005f;
		f.max = 10.f;
		f.default_value = 0.002f;
		f.space = ModSpace::Log;
		break;
	case WfmOpParam::Decay:
		f.min = 0.0005f;
		f.max = 10.f;
		f.default_value = 0.3f;
		f.space = ModSpace::Log;
		break;
	case WfmOpParam::Sustain:
		f.default_value = 1.f;
		f.space = ModSpace::Level;
		break;
	case WfmOpParam::Release:
		f.min = 0.0005f;
		f.max = 10.f;
		f.default_value = 0.1f;
		f.space = ModSpace::Log;
		break;
	}
	return f;
}

constexpr std::array<FloatParam, kWfmParamCount> kParams = [] {
	std::array<FloatParam, kWfmParamCount> p{};
	for (std::size_t k = 0; k < kWfmOps; ++k) {
		for (std::size_t q = 0; q < kWfmOpParams; ++q) {
			p[(k * kWfmOpParams) + q] = op_param(k, static_cast<WfmOpParam>(q));
		}
	}
	for (uint32_t i = 0; i < kWfmOps * kWfmOps; ++i) {
		p[kWfmPhaseDepthBase + i] = {.id = ParamId{kWfmPhaseDepthBase + i},
		                             .name = std::string_view{kNames[kWfmPhaseDepthBase + i].data()}};
		p[kWfmPositionDepthBase + i] = {.id = ParamId{kWfmPositionDepthBase + i},
		                                .name = std::string_view{kNames[kWfmPositionDepthBase + i].data()},
		                                .min = -1.f};
	}
	p[kWfmCutoff] = {.id = ParamId{kWfmCutoff},
	                 .name = std::string_view{kNames[kWfmCutoff].data()},
	                 .min = 20.f,
	                 .max = 20000.f,
	                 .default_value = 20000.f,
	                 .space = ModSpace::Log};
	p[kWfmResonance] = {.id = ParamId{kWfmResonance},
	                    .name = std::string_view{kNames[kWfmResonance].data()},
	                    .min = 0.5f,
	                    .max = 40.f,
	                    .default_value = 0.70710678f};
	const auto unit = [](uint32_t id, float default_value) {
		return FloatParam{.id = ParamId{id},
		                  .name = std::string_view{kNames[id].data()},
		                  .min = 0.f,
		                  .max = 1.f,
		                  .default_value = default_value};
	};
	p[kWfmShaperAmount] = unit(kWfmShaperAmount, 0.f);
	p[kWfmLpgLevel] = unit(kWfmLpgLevel, 1.f);
	p[kWfmLpgColour] = unit(kWfmLpgColour, 0.5f);
	p[kWfmLpgDecay] = unit(kWfmLpgDecay, 0.5f);
	return p;
}();

template <class V>
[[nodiscard]] V at(std::span<const V> values, uint32_t id) {
	return values[id];
}

} // namespace

float detail::snapped_ratio(float coarse) {
	const float c = std::clamp(std::isnan(coarse) ? 1.f : coarse, 0.5f, 32.f);
	return c < 0.75f ? 0.5f : std::round(c);
}

template <class V>
pool::WfmPartControlsT<V> detail::wfm_controls(const pool::WfmStage::Shared& shared, std::span<const V> values,
                                               std::span<const PartInput, dsp::kLanesOf<V>> parts,
                                               const RowContext& context) {
	pool::WfmPartControlsT<V> c;
	// Each operator's frequency per lane: the note's, times its snapped ratio and fine, or its fixed Hz; then its
	// detune
	for (std::size_t l = 0; l < parts.size(); ++l) {
		const float note = parts[l].on.note + parts[l].tuning;
		const float f1 = 440.f * std::exp2((note - 69.f) / 12.f) / context.sample_rate;
		for (std::size_t k = 0; k < kWfmOps; ++k) {
			const auto lane = [&](WfmOpParam p) { return dsp::lane_of(at(values, wfm_op_param(k, p)), l); };
			const float fine = std::clamp(std::isnan(lane(WfmOpParam::Fine)) ? 0.f : lane(WfmOpParam::Fine), -1.f, 1.f);
			const float hz =
			    std::clamp(std::isnan(lane(WfmOpParam::FixedHz)) ? 440.f : lane(WfmOpParam::FixedHz), 1.f, 10000.f);
			const float detune =
			    std::clamp(std::isnan(lane(WfmOpParam::Detune)) ? 0.f : lane(WfmOpParam::Detune), -50.f, 50.f);
			// A ratio's frequency is exact (a power of two, or an integer, times f1) until fine moves it
			float f = hz / context.sample_rate;
			if (!shared.fixed[k]) {
				f = f1 * detail::snapped_ratio(lane(WfmOpParam::Coarse));
				f = fine == 0.f ? f : f * std::exp2(fine / 12.f);
			}
			dsp::put_lane(c.op[k].frequency, l, detune == 0.f ? f : f * std::exp2(detune / 1200.f));
		}
	}
	for (std::size_t k = 0; k < kWfmOps; ++k) {
		c.op[k].position = at(values, wfm_op_param(k, WfmOpParam::Position));
		c.op[k].out = at(values, wfm_op_param(k, WfmOpParam::Output));
		c.op[k].mod = at(values, wfm_op_param(k, WfmOpParam::Mod));
		// Seconds to samples at the output rate (the stage's envelopes step in output samples)
		c.op[k].attack = at(values, wfm_op_param(k, WfmOpParam::Attack)) * V{context.sample_rate};
		c.op[k].decay = at(values, wfm_op_param(k, WfmOpParam::Decay)) * V{context.sample_rate};
		c.op[k].sustain = at(values, wfm_op_param(k, WfmOpParam::Sustain));
		c.op[k].release = at(values, wfm_op_param(k, WfmOpParam::Release)) * V{context.sample_rate};
		for (std::size_t i = 0; i < kWfmOps; ++i) {
			const auto pair = static_cast<uint32_t>((k * kWfmOps) + i);
			c.phase_depth[k][i] = at(values, kWfmPhaseDepthBase + pair);
			c.position_depth[k][i] = at(values, kWfmPositionDepthBase + pair);
		}
	}
	return c;
}

void WfmRow::prepare() {
	dsp::fp::build_saw_bands();
	dsp::fp::build_macro_curves(); // the shaper's Fold, Fold2 and Table read them
}

std::span<const FloatParam> WfmRow::params() {
	return kParams;
}

WfmRow::Shared WfmRow::shared_for(const Sound& sound, std::span<const float> /*values*/,
                                  const RowContext& /*context*/) {
	return {pool::wfm_shared_for(sound), pool::ShaperStage::Shared{.kind = sound.tone.shaper},
	        pool::FilterAmpStage::Shared{.path = sound.tone.filter_amp}};
}

WfmRow::Settings WfmRow::settings_for(const Sound& /*sound*/, const dsp::fp::Program& amp,
                                      const RowContext& /*context*/) {
	return {pool::NoSettings{}, pool::NoSettings{},
	        pool::FilterAmpStage::SettingsT{.program = dsp::fp::Envelope::coefficients({.program = amp})}};
}

pool::CostTable WfmRow::costs_for(const Sound& sound) {
	const pool::CostTable voice = pool::wfm_costs_for(sound);
	return voice + pool::tone_costs(sound.tone);
}

template <class V>
void WfmRow::controls(const Shared& shared, std::span<const V> values,
                      std::span<const PartInput, dsp::kLanesOf<V>> parts, const RowContext& context,
                      BlocksT<V>& blocks) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	std::get<0>(blocks) = pool::WfmStage::block<V>(
	    std::get<0>(shared), detail::wfm_controls<V>(std::get<0>(shared), values, parts, context));
	tone_controls<V>(std::get<2>(shared).path,
	                 {.cutoff = kWfmCutoff,
	                  .resonance = kWfmResonance,
	                  .shaper_amount = kWfmShaperAmount,
	                  .lpg_level = kWfmLpgLevel,
	                  .lpg_colour = kWfmLpgColour,
	                  .lpg_decay = kWfmLpgDecay},
	                 values, parts, context, std::get<1>(blocks), std::get<2>(blocks));
}

// The bank widths the pool renders: one part, Poly2, Poly4
template pool::WfmPartControlsT<dsp::f32> detail::wfm_controls<dsp::f32>(const pool::WfmStage::Shared&,
                                                                         std::span<const dsp::f32>,
                                                                         std::span<const PartInput, 1>,
                                                                         const RowContext&);
template pool::WfmPartControlsT<dsp::Pack<dsp::f32, 2>>
detail::wfm_controls<dsp::Pack<dsp::f32, 2>>(const pool::WfmStage::Shared&, std::span<const dsp::Pack<dsp::f32, 2>>,
                                             std::span<const PartInput, 2>, const RowContext&);
template pool::WfmPartControlsT<dsp::Pack<dsp::f32, 4>>
detail::wfm_controls<dsp::Pack<dsp::f32, 4>>(const pool::WfmStage::Shared&, std::span<const dsp::Pack<dsp::f32, 4>>,
                                             std::span<const PartInput, 4>, const RowContext&);
template void WfmRow::controls<dsp::f32>(const Shared&, std::span<const dsp::f32>, std::span<const PartInput, 1>,
                                         const RowContext&, BlocksT<dsp::f32>&);
template void WfmRow::controls<dsp::Pack<dsp::f32, 2>>(const Shared&, std::span<const dsp::Pack<dsp::f32, 2>>,
                                                       std::span<const PartInput, 2>, const RowContext&,
                                                       BlocksT<dsp::Pack<dsp::f32, 2>>&);
template void WfmRow::controls<dsp::Pack<dsp::f32, 4>>(const Shared&, std::span<const dsp::Pack<dsp::f32, 4>>,
                                                       std::span<const PartInput, 4>, const RowContext&,
                                                       BlocksT<dsp::Pack<dsp::f32, 4>>&);

} // namespace deluge::instruments::modern::audio::rows
