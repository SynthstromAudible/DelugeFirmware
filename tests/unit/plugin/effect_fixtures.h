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

#include "plugin/effect.h"
#include "plugin/events.h"
#include "plugin/instrument.h"
#include "plugin/plugin.h"
#include "plugin/types/activate.h"
#include "plugin/types/float_param.h"
#include "plugin/types/mod_space.h"
#include "plugin/types/param.h"
#include "plugin/types/placement.h"
#include "plugin/types/plugin_id.h"
#include "plugin/types/resource.h"
#include "serialization/tree.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <map>
#include <new>
#include <numbers>
#include <span>
#include <string_view>
#include <utility>
#include <variant>

import deluge.serialization.value;

/// @file
/// @brief Two small effects the effect specs drive: a gliding gain and a ringing echo that takes its line from the
/// host. Both have the dry/wet every effect has.
namespace spec_fx {

using namespace deluge::plugin;

/// @brief The effect specs' host: counts every allocation and free, and can refuse Large ones.
struct Host {
	std::map<void*, std::pair<std::size_t, Placement>> live;
	std::size_t allocations = 0;
	std::size_t frees = 0;
	bool refuse_large = false;
	uint32_t tick = 0;

	void admit(uint32_t /*cycles*/) {}
	[[nodiscard]] int32_t direness() const { return 0; }
	[[nodiscard]] uint32_t clock() const { return 0; }
	[[nodiscard]] void* allocate(std::size_t bytes, std::size_t align, Placement where) {
		if (refuse_large && where == Placement::Large) {
			return nullptr;
		}
		void* p = ::operator new(bytes, std::align_val_t{std::max<std::size_t>(align, 64)}, std::nothrow);
		if (p != nullptr) {
			live[p] = {bytes, where};
			++allocations;
		}
		return p;
	}
	void free(void* p) {
		if (p == nullptr) {
			return;
		}
		live.erase(p);
		++frees;
		::operator delete(p, std::align_val_t{64});
	}
	void request_main() {}
	[[nodiscard]] ResourceHandle request(ResourceKind /*kind*/, std::string_view /*path*/) { return kNoResource; }
	void release(ResourceHandle /*handle*/) {}
	[[nodiscard]] const void* view(ResourceHandle /*handle*/) const { return nullptr; }
};

/// @brief Equal-power dry/wet of one sample: @p mix 0 dry, 1 wet.
[[nodiscard]] inline float mix_sample(float dry, float wet, float mix) {
	const float angle = mix * (std::numbers::pi_v<float> / 2.f);
	return (dry * std::cos(angle)) + (wet * std::sin(angle));
}

/// @brief True when every sample of @p left and @p right is zero.
[[nodiscard]] inline bool silent(std::span<const float> left, std::span<const float> right) {
	return std::ranges::all_of(left, [](float s) { return s == 0.f; })
	       && std::ranges::all_of(right, [](float s) { return s == 0.f; });
}

/// @brief A gain: param 0 (0–2, default 1) gliding linearly across a block from the last block's value to the new one.
template <class H>
class Gain {
public:
	struct State {
		float gain = 1.f;
		float mix = 1.f;
		bool operator==(const State&) const = default;
	};
	static constexpr ParamId kGain{0};

	static constexpr PluginDescriptor descriptor() { return {.id = PluginId{"spec.gain"}, .kind = PluginKind::Effect}; }
	static deluge::serialization::Value encode(const State& state, const CodecContext& /*context*/) {
		auto map = deluge::serialization::Value::make_map();
		map.set("gain", deluge::serialization::Value::make_integer(std::bit_cast<uint32_t>(state.gain)));
		map.set("mix", deluge::serialization::Value::make_integer(std::bit_cast<uint32_t>(state.mix)));
		return map;
	}
	static std::expected<void, StateError> decode(const deluge::serialization::Value& value, State& out,
	                                              const CodecContext& /*context*/) {
		if (!value.is_map()) {
			return std::unexpected(StateError::NotAMap);
		}
		if (const auto bits = deluge::serialization::int_of(value.find("gain"))) {
			out.gain = std::bit_cast<float>(static_cast<uint32_t>(*bits));
		}
		if (const auto bits = deluge::serialization::int_of(value.find("mix"))) {
			out.mix = std::bit_cast<float>(static_cast<uint32_t>(*bits));
		}
		return {};
	}
	static std::span<const FloatParam> params() {
		static constexpr std::array<FloatParam, 2> kParams{
		    FloatParam{.id = kGain,
			           .name = "gain",
			           .min = 0.f,
			           .max = 2.f,
			           .default_value = 1.f,
			           .space = ModSpace::Level,
			           .scope = ModScope::Layer},
		    FloatParam{.id = kDryWetParam,
			           .name = "dry/wet",
			           .min = 0.f,
			           .max = 1.f,
			           .default_value = 1.f,
			           .scope = ModScope::Layer},
		};
		return kParams;
	}
	[[nodiscard]] float value(ParamId id) const {
		if (id == kGain) {
			return state_.gain;
		}
		return id == kDryWetParam ? state_.mix : 0.f;
	}
	[[nodiscard]] const State& state() const { return state_; }
	bool activate(const Activate& /*activate*/, H& /*host*/) {
		applied_ = state_;
		return true;
	}
	void deactivate() {}
	bool set_state(const State& state) {
		state_ = state;
		return true;
	}
	void start_processing() {}
	void stop_processing() {}
	Status process(EffectBlock& block) {
		blocks += block.frames > 0 ? 1 : 0;
		for (const Event& e : block.events) {
			if (const auto* p = std::get_if<ParamValue>(&e.body)) {
				if (p->id == kGain) {
					state_.gain = p->value;
				}
				else if (p->id == kDryWetParam) {
					state_.mix = p->value;
				}
			}
		}
		const bool input_silent = silent(block.left, block.right);
		const float n = static_cast<float>(block.frames);
		if (applied_.mix != 0.f || state_.mix != 0.f) {
			for (uint32_t i = 0; i < block.frames; ++i) {
				const float t = static_cast<float>(i) / n;
				const float g = applied_.gain + ((state_.gain - applied_.gain) * t);
				const float m = applied_.mix + ((state_.mix - applied_.mix) * t);
				block.left[i] = mix_sample(block.left[i], block.left[i] * g, m);
				block.right[i] = mix_sample(block.right[i], block.right[i] * g, m);
			}
		}
		applied_ = state_;
		return input_silent ? Status::Sleep : Status::Continue;
	}
	[[nodiscard]] uint32_t cost_per_sample() const { return 4; }
	uint32_t blocks = 0; ///< Blocks of audio processed, for specs that look inside.

private:
	State state_;
	State applied_; ///< The values the last block ended on.
};

/// @brief A one-pole feedback echo of kLength samples a channel, its line from the host (Large) in activate.
template <class H>
class Ringer {
public:
	struct State {
		float mix = 1.f;
		bool operator==(const State&) const = default;
	};
	static constexpr std::size_t kLength = 1000;
	static constexpr float kFeedback = 0.5f;

	static constexpr PluginDescriptor descriptor() {
		return {.id = PluginId{"spec.ringer"}, .kind = PluginKind::Effect};
	}
	static deluge::serialization::Value encode(const State& state, const CodecContext& /*context*/) {
		auto map = deluge::serialization::Value::make_map();
		map.set("mix", deluge::serialization::Value::make_integer(std::bit_cast<uint32_t>(state.mix)));
		return map;
	}
	static std::expected<void, StateError> decode(const deluge::serialization::Value& value, State& out,
	                                              const CodecContext& /*context*/) {
		if (!value.is_map()) {
			return std::unexpected(StateError::NotAMap);
		}
		if (const auto bits = deluge::serialization::int_of(value.find("mix"))) {
			out.mix = std::bit_cast<float>(static_cast<uint32_t>(*bits));
		}
		return {};
	}
	static std::span<const FloatParam> params() {
		static constexpr std::array<FloatParam, 1> kParams{
		    FloatParam{.id = kDryWetParam,
			           .name = "dry/wet",
			           .min = 0.f,
			           .max = 1.f,
			           .default_value = 1.f,
			           .scope = ModScope::Layer},
		};
		return kParams;
	}
	[[nodiscard]] float value(ParamId id) const { return id == kDryWetParam ? state_.mix : 0.f; }
	[[nodiscard]] const State& state() const { return state_; }
	bool activate(const Activate& /*activate*/, H& host) {
		host_ = &host;
		line_ = static_cast<float*>(host.allocate(2 * kLength * sizeof(float), alignof(float), Placement::Large));
		if (line_ == nullptr) {
			return false;
		}
		std::fill_n(line_, 2 * kLength, 0.f);
		at_ = 0;
		return true;
	}
	void deactivate() {
		host_->free(line_);
		line_ = nullptr;
	}
	bool set_state(const State& state) {
		state_ = state;
		return true;
	}
	void start_processing() {}
	void stop_processing() {}
	Status process(EffectBlock& block) {
		for (const Event& e : block.events) {
			if (const auto* p = std::get_if<ParamValue>(&e.body); p != nullptr && p->id == kDryWetParam) {
				state_.mix = p->value;
			}
		}
		const bool input_silent = silent(block.left, block.right);
		for (uint32_t i = 0; i < block.frames; ++i) {
			float* l = line_ + at_;
			float* r = line_ + kLength + at_;
			const float wet_l = block.left[i] + (kFeedback * *l);
			const float wet_r = block.right[i] + (kFeedback * *r);
			*l = wet_l;
			*r = wet_r;
			block.left[i] = mix_sample(block.left[i], wet_l, state_.mix);
			block.right[i] = mix_sample(block.right[i], wet_r, state_.mix);
			at_ = (at_ + 1) % kLength;
		}
		if (!input_silent) {
			return Status::Continue;
		}
		const bool rings = std::any_of(line_, line_ + (2 * kLength), [](float s) { return std::abs(s) > 1e-6f; });
		return rings ? Status::Tail : Status::Sleep;
	}
	[[nodiscard]] uint32_t cost_per_sample() const { return 10; }
	/// The line's newest sample of the left channel, for specs that look inside.
	[[nodiscard]] float last_written() const { return line_[(at_ + kLength - 1) % kLength]; }

private:
	H* host_ = nullptr;
	State state_;
	float* line_ = nullptr;
	std::size_t at_ = 0;
};

} // namespace spec_fx
