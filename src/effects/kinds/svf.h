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
#include "dsp/float/filter/svf.h"
#include "dsp/float/math/param_ramp.h"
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
#include <cstdint>
#include <expected>
#include <span>

/// @file
/// @brief deluge.fx.svf: fp::Svf as a slot kind, stereo, its coefficients gliding across a block.
namespace deluge::effects::kinds {

/// @brief The state-variable filter (low-pass, band-pass, high-pass, notch) over both channels, one lane each.
/// @details Each block computes the target coefficients and steps k, a1, a2, a3 linearly per sample from the last
/// block's (a fresh effect takes the target at once), so a constant setting renders what fp::Svf renders. Every mode
/// moves the state identically, so a mode change crossfades the two modes' outputs over the next block.
template <class H>
class SvfFx {
	using V = dsp::Pack<dsp::f32, 2>;
	using Svf = dsp::fp::Svf;

public:
	using State = NoState;
	static constexpr plugin::ParamId kMode{0};
	static constexpr plugin::ParamId kCutoff{1};
	static constexpr plugin::ParamId kQ{2};

	static constexpr plugin::PluginDescriptor descriptor() {
		return {.id = plugin::PluginId{"deluge.fx.svf"}, .version = 1, .kind = plugin::PluginKind::Effect};
	}
	static serialization::Value encode(const State& /*state*/, const plugin::CodecContext& /*context*/) {
		return encode_nothing();
	}
	static std::expected<void, plugin::StateError> decode(const serialization::Value& value, State& /*out*/,
	                                                      const plugin::CodecContext& /*context*/) {
		return decode_nothing(value);
	}
	static std::span<const plugin::FloatParam> params() {
		static constexpr std::array<plugin::FloatParam, 4> kParams{
		    plugin::FloatParam{.id = kMode,
		                       .name = "mode",
		                       .min = 0.f,
		                       .max = 3.f,
		                       .default_value = 0.f,
		                       .flags = plugin::ParamFlags{plugin::ParamFlag::Stepped},
		                       .scope = plugin::ModScope::Layer},
		    plugin::FloatParam{.id = kCutoff,
		                       .name = "cutoff",
		                       .min = 20.f,
		                       .max = 20000.f,
		                       .default_value = 2000.f,
		                       .space = plugin::ModSpace::Log,
		                       .scope = plugin::ModScope::Layer},
		    plugin::FloatParam{.id = kQ,
		                       .name = "q",
		                       .min = 0.5f,
		                       .max = 40.f,
		                       .default_value = 0.70710678f,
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
		return true;
	}
	void deactivate() {}
	bool set_state(const State& state) {
		state_ = state;
		return true;
	}
	void start_processing() {}
	void stop_processing() {}
	/// Measured on the A9 (docs/dev/a9_dsp_performance.md, "The slot chain (F3a-1)").
	[[nodiscard]] uint32_t cost_per_sample() const { return 150; }

	plugin::Status process(plugin::EffectBlock& block) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		values_.take(block.events);
		if (block.frames == 0) {
			return plugin::Status::Continue; // a params flush: the values, nothing rendered, the glide kept for the
			                                 // next block
		}
		const auto mode = static_cast<Svf::Mode>(std::lround(values_[kMode]));
		const Svf::Coefficients target = Svf::coefficients(
		    {.cutoff = values_[kCutoff] / sample_rate_, .q = values_[kQ], .mode = Svf::Mode::LOW_PASS});
		if (fresh_) {
			now_ = target;
			mode_ = mode;
			fresh_ = false;
		}
		const dsp::f32 inv_n = dsp::fp::ramp_inverse(block.frames);
		const dsp::f32 dk = dsp::fp::ramp_step(target.k, now_.k, inv_n);
		const dsp::f32 da1 = dsp::fp::ramp_step(target.a1, now_.a1, inv_n);
		const dsp::f32 da2 = dsp::fp::ramp_step(target.a2, now_.a2, inv_n);
		const dsp::f32 da3 = dsp::fp::ramp_step(target.a3, now_.a3, inv_n);
		const Svf::Mode from = mode_;
		mode_ = mode;
		mix_.start(values_[plugin::kDryWetParam], block.frames);
		const float input_peak = block_peak(block.left, block.right);
		for (uint32_t i = 0; i < block.frames; ++i) {
			const dsp::f32 k = dsp::fp::ramp_next(now_.k, dk);
			const dsp::f32 a1 = dsp::fp::ramp_next(now_.a1, da1);
			const dsp::f32 a2 = dsp::fp::ramp_next(now_.a2, da2);
			const dsp::f32 a3 = dsp::fp::ramp_next(now_.a3, da3);
			V x{};
			x.set(0, block.left[i]);
			x.set(1, block.right[i]);
			V v2{};
			const V v1 = dsp::fp::svf_tick(V{a1}, V{a2}, V{a3}, filter_.ic1, filter_.ic2, x, v2);
			V y = output(mode, x, v1, v2, V{k});
			if (from != mode) {
				const V was = output(from, x, v1, v2, V{k});
				const V t{static_cast<dsp::f32>(i + 1) * inv_n};
				y = was + ((y - was) * t);
			}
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
	/// The output of @p mode from one tick, as fp::Svf::step forms it.
	[[nodiscard]] static V output(Svf::Mode mode, V x, V v1, V v2, V k) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		switch (mode) {
		case Svf::Mode::BAND_PASS:
			return v1;
		case Svf::Mode::HIGH_PASS:
			return (x - (k * v1)) - v2;
		case Svf::Mode::NOTCH:
			return x - (k * v1);
		case Svf::Mode::LOW_PASS:
		default:
			return v2;
		}
	}

	State state_;
	ParamValues<4> values_{params()};
	float sample_rate_ = 44100.f;
	bool fresh_ = true;
	Svf::Coefficients now_{};
	Svf::Mode mode_ = Svf::Mode::LOW_PASS;
	Svf::StateT<V> filter_{};
	DryWet mix_;
};

} // namespace deluge::effects::kinds
