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

#include "dsp/core/pack.h"
#include "dsp/core/pack_f32.h"
#include "dsp/core/sample.h"
#include "dsp/float/filter/ladder.h"
#include "dsp/float/math/param_ramp.h"
#include "dsp/float/mod/drift.h"
#include "effects/kinds/kind_support.h"
#include "plugin/effect.h"
#include "plugin/instrument.h"
#include "plugin/plugin.h"
#include "plugin/types/mod_space.h"
#include "plugin/types/param.h"
#include "plugin/types/param_mapping.h"
#include "plugin/types/plugin_id.h"
#include "serialization/value.h"

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>

/// @file
/// @brief deluge.fx.ladder: fp::Ladder as a slot kind, stereo, its cutoff wandering by fp::Drift, its coefficients
/// gliding across a block.
namespace deluge::effects::kinds {

/// @brief The four-pole ladder (LP24, LP12, HP, BP; clean or driven) over both channels, one lane each.
/// @details Each block computes the target coefficients (the cutoff moved by the drift, up to 5% at full deflection,
/// linearised) and steps G, G⁴, β, k, r, the input gain and the tap weights linearly per sample from the last block's
/// (a fresh effect takes the target at once), so a constant setting without drift renders what fp::Ladder renders.
/// The flavour switches at a block edge: the two flavours share the state, as the kernel's own mode change does.
template <class H>
class LadderFx {
	using V = dsp::Pack<dsp::f32, 2>;
	using Ladder = dsp::fp::Ladder;

public:
	using State = NoState;
	static constexpr plugin::ParamId kResponse{0};
	static constexpr plugin::ParamId kMode{1};
	static constexpr plugin::ParamId kCutoff{2};
	static constexpr plugin::ParamId kResonance{3};
	static constexpr plugin::ParamId kDrive{4};
	static constexpr plugin::ParamId kDrift{5};
	/// The cutoff's wander at full drift and full deflection, as a fraction.
	static constexpr dsp::f32 kDriftDepth = 0.05f;
	/// The drift's time constant, in blocks.
	static constexpr dsp::f32 kDriftTime = 32.f;

	static constexpr plugin::PluginDescriptor descriptor() {
		return {.id = plugin::PluginId{"deluge.fx.ladder"}, .version = 1, .kind = plugin::PluginKind::Effect};
	}
	static serialization::Value encode(const State& /*state*/, const plugin::CodecContext& /*context*/) {
		return encode_nothing();
	}
	static std::expected<void, plugin::StateError> decode(const serialization::Value& value, State& /*out*/,
	                                                      const plugin::CodecContext& /*context*/) {
		return decode_nothing(value);
	}
	static std::span<const plugin::FloatParam> params() {
		static constexpr std::array<plugin::FloatParam, 7> kParams{
		    plugin::FloatParam{.id = kResponse,
		                       .name = "response",
		                       .min = 0.f,
		                       .max = 3.f,
		                       .default_value = 0.f,
		                       .flags = plugin::ParamFlag::Stepped,
		                       .scope = plugin::ModScope::Layer},
		    plugin::FloatParam{.id = kMode,
		                       .name = "mode",
		                       .min = 0.f,
		                       .max = 1.f,
		                       .default_value = 0.f,
		                       .flags = plugin::ParamFlag::Stepped,
		                       .scope = plugin::ModScope::Layer},
		    plugin::FloatParam{.id = kCutoff,
		                       .name = "cutoff",
		                       .min = 20.f,
		                       .max = 20000.f,
		                       .default_value = 2000.f,
		                       .space = plugin::ModSpace::Log,
		                       .scope = plugin::ModScope::Layer},
		    plugin::FloatParam{.id = kResonance,
		                       .name = "resonance",
		                       .min = 0.f,
		                       .max = 4.5f,
		                       .default_value = 0.f,
		                       .scope = plugin::ModScope::Layer},
		    plugin::FloatParam{.id = kDrive,
		                       .name = "drive",
		                       .min = 1.f,
		                       .max = 8.f,
		                       .default_value = 1.f,
		                       .space = plugin::ModSpace::Log,
		                       .scope = plugin::ModScope::Layer},
		    plugin::FloatParam{.id = kDrift,
		                       .name = "drift",
		                       .min = 0.f,
		                       .max = 1.f,
		                       .default_value = 0.f,
		                       .scope = plugin::ModScope::Layer},
		    kDryWet,
		};
		return kParams;
	}

	[[nodiscard]] float value(plugin::ParamId id) const { return values_[id]; }
	[[nodiscard]] const State& state() const { return state_; }
	bool activate(const plugin::Activate& activate, H& /*host*/) {
		sample_rate_ = activate.sample_rate;
		fresh_ = true;
		filter_ = {};
		drift_.configure({.time_blocks = kDriftTime, .seed = 1});
		return true;
	}
	void deactivate() {}
	bool set_state(const State& state) {
		state_ = state;
		return true;
	}
	void start_processing() {}
	void stop_processing() {}
	/// Not yet measured: the SVF's measured cost scaled by the kernels' relative work (four stages and the tap mix;
	/// DRIVE's trial pass doubles them).
	[[nodiscard]] uint32_t cost_per_sample() const { return values_[kMode] >= 0.5f ? 900 : 450; }

	plugin::Status process(plugin::EffectBlock& block) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		values_.take(block.events);
		if (block.frames == 0) {
			return plugin::Status::Continue; // a params flush: the values, nothing rendered, the glide kept for the
			                                 // next block
		}
		const auto response = static_cast<Ladder::Response>(std::lround(values_[kResponse]));
		const auto mode = values_[kMode] >= 0.5f ? Ladder::Mode::DRIVE : Ladder::Mode::CLEAN;
		const dsp::f32 wander = drift_.next() * (values_[kDrift] * kDriftDepth);
		const Ladder::Coefficients target =
		    Ladder::coefficients({.cutoff = (values_[kCutoff] / sample_rate_) * (1.f + wander),
		                          .resonance = values_[kResonance],
		                          .drive = values_[kDrive],
		                          .response = response,
		                          .morph_to = response,
		                          .mode = mode});
		if (fresh_) {
			now_ = target;
			fresh_ = false;
		}
		const dsp::f32 inv_n = dsp::fp::ramp_inverse(block.frames);
		Ladder::Coefficients step{};
		step.G = dsp::fp::ramp_step(target.G, now_.G, inv_n);
		step.G4 = dsp::fp::ramp_step(target.G4, now_.G4, inv_n);
		step.beta = dsp::fp::ramp_step(target.beta, now_.beta, inv_n);
		step.k = dsp::fp::ramp_step(target.k, now_.k, inv_n);
		step.r = dsp::fp::ramp_step(target.r, now_.r, inv_n);
		step.in_gain = dsp::fp::ramp_step(target.in_gain, now_.in_gain, inv_n);
		for (std::size_t w = 0; w < 5; ++w) {
			step.w[w] = dsp::fp::ramp_step(target.w[w], now_.w[w], inv_n);
		}
		mix_.start(values_[plugin::kDryWetParam], block.frames);
		const float input_peak = block_peak(block.left, block.right);
		for (uint32_t i = 0; i < block.frames; ++i) {
			Ladder::CoefficientsT<V> c{.G = V{dsp::fp::ramp_next(now_.G, step.G)},
			                           .G4 = V{dsp::fp::ramp_next(now_.G4, step.G4)},
			                           .beta = V{dsp::fp::ramp_next(now_.beta, step.beta)},
			                           .k = V{dsp::fp::ramp_next(now_.k, step.k)},
			                           .r = V{dsp::fp::ramp_next(now_.r, step.r)},
			                           .in_gain = V{dsp::fp::ramp_next(now_.in_gain, step.in_gain)},
			                           .w = {},
			                           .mode = mode};
			for (std::size_t w = 0; w < 5; ++w) {
				c.w[w] = V{dsp::fp::ramp_next(now_.w[w], step.w[w])};
			}
			V x{};
			x.set(0, block.left[i]);
			x.set(1, block.right[i]);
			const V y = mode == Ladder::Mode::DRIVE ? Ladder::step<Ladder::Mode::DRIVE, V>(c, {}, filter_, x)
			                                        : Ladder::step<Ladder::Mode::CLEAN, V>(c, {}, filter_, x);
			block.left[i] = mix_(x.get(0), y.get(0), i);
			block.right[i] = mix_(x.get(1), y.get(1), i);
		}
		now_ = target;
		const plugin::Status status = settle(block, input_peak, 1e-6f);
		if (status == plugin::Status::Sleep) {
			filter_ = {};
		}
		return status;
	}

private:
	State state_;
	ParamValues<7> values_{params()};
	float sample_rate_ = 44100.f;
	bool fresh_ = true;
	Ladder::Coefficients now_{};
	Ladder::StateT<V> filter_{};
	dsp::fp::Drift drift_;
	DryWet mix_;
};

} // namespace deluge::effects::kinds
