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
#include "plugin/types/mod_space.h"
#include "plugin/types/param.h"
#include "serialization/value.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <numbers>
#include <span>
#include <variant>

/// @file
/// @brief What every slot kind shares: its param values (the host keeps them, so a kind's state holds only its code
/// paths), the equal-power dry/wet that glides across a block, and the tail test.
namespace deluge::effects::kinds {

/// @brief A kind's param values, by its params' order, set by ParamValue events; read by id.
/// @tparam N The kind's param count.
template <std::size_t N>
class ParamValues {
public:
	/// @brief Each param at its default.
	explicit ParamValues(std::span<const plugin::FloatParam> params) {
		for (std::size_t i = 0; i < N; ++i) {
			ids_[i] = params[i].id;
			values_[i] = params[i].default_value;
			min_[i] = params[i].min;
			max_[i] = params[i].max;
		}
	}
	/// @brief Takes every ParamValue in @p events, clamped to its param's range; a value that is not a number, and
	/// every other event, is ignored (a kind's params are not modulatable through CLAP: its owner hands it values).
	void take(std::span<const plugin::Event> events) {
		for (const plugin::Event& e : events) {
			if (const auto* p = std::get_if<plugin::ParamValue>(&e.body); p != nullptr && !std::isnan(p->value)) {
				for (std::size_t i = 0; i < N; ++i) {
					if (ids_[i] == p->id) {
						values_[i] = std::clamp(p->value, min_[i], max_[i]);
					}
				}
			}
		}
	}
	/// @return The value of @p id, 0 for an id it does not have.
	[[nodiscard]] float operator[](plugin::ParamId id) const {
		for (std::size_t i = 0; i < N; ++i) {
			if (ids_[i] == id) {
				return values_[i];
			}
		}
		return 0.f;
	}

private:
	std::array<plugin::ParamId, N> ids_{};
	std::array<float, N> values_{};
	std::array<float, N> min_{};
	std::array<float, N> max_{};
};

/// @brief The dry/wet param every kind has.
inline constexpr plugin::FloatParam kDryWet{.id = plugin::kDryWetParam,
                                            .name = "dry/wet",
                                            .min = 0.f,
                                            .max = 1.f,
                                            .default_value = 1.f,
                                            .scope = plugin::ModScope::Layer};

/// @brief Equal-power dry/wet: dry·cos(m·π/2) + wet·sin(m·π/2), its two gains moving linearly across a block from
/// the last block's mix to the new one. At 0 throughout it passes the dry signal exactly, at 1 the wet.
class DryWet {
public:
	/// @brief Starts a block of @p frames towards @p mix (a fresh one starts there).
	void start(float mix, uint32_t frames) {
		const float from = fresh_ ? mix : to_;
		fresh_ = false;
		to_ = mix;
		dry_only_ = from == 0.f && mix == 0.f;
		wet_only_ = from == 1.f && mix == 1.f;
		const float inv = frames == 0 ? 0.f : 1.f / static_cast<float>(frames);
		const float d0 = std::cos(from * (std::numbers::pi_v<float> / 2.f));
		const float w0 = std::sin(from * (std::numbers::pi_v<float> / 2.f));
		const float d1 = std::cos(mix * (std::numbers::pi_v<float> / 2.f));
		const float w1 = std::sin(mix * (std::numbers::pi_v<float> / 2.f));
		dry_ = d0;
		wet_ = w0;
		dry_step_ = (d1 - d0) * inv;
		wet_step_ = (w1 - w0) * inv;
	}
	/// @return Sample @p i of the block: @p dry and @p wet mixed.
	[[nodiscard]] float operator()(float dry, float wet, uint32_t i) const {
		if (dry_only_) {
			return dry;
		}
		if (wet_only_) {
			return wet;
		}
		const auto t = static_cast<float>(i);
		return (dry * (dry_ + (dry_step_ * t))) + (wet * (wet_ + (wet_step_ * t)));
	}

private:
	bool fresh_ = true;
	bool dry_only_ = false;
	bool wet_only_ = true;
	float to_ = 1.f;
	float dry_ = 0.f;
	float wet_ = 1.f;
	float dry_step_ = 0.f;
	float wet_step_ = 0.f;
};

/// @return The largest magnitude in @p left and @p right.
[[nodiscard]] inline float block_peak(std::span<const float> left, std::span<const float> right) {
	float p = 0.f;
	for (const float s : left) {
		p = std::max(p, std::abs(s));
	}
	for (const float s : right) {
		p = std::max(p, std::abs(s));
	}
	return p;
}

/// @brief A block's status from its input's and output's peaks: Continue while there is input, Tail while the output
/// still sounds above @p floor after it stops, else Sleep.
[[nodiscard]] inline plugin::Status tail_status(float input_peak, float output_peak, float floor) {
	if (input_peak > 0.f) {
		return plugin::Status::Continue;
	}
	return output_peak > floor ? plugin::Status::Tail : plugin::Status::Sleep;
}

/// @brief Ends a block with its status: on Sleep (silent input, the output decayed below @p floor) the block is
/// written as exact silence, so a decaying tail never leaves subnormal samples; the caller resets its own state then.
[[nodiscard]] inline plugin::Status settle(plugin::EffectBlock& block, float input_peak, float floor) {
	const plugin::Status status = tail_status(input_peak, block_peak(block.left, block.right), floor);
	if (status == plugin::Status::Sleep) {
		std::ranges::fill(block.left, 0.f);
		std::ranges::fill(block.right, 0.f);
	}
	return status;
}

/// @brief A pitch in semitones (69 the A at 440 Hz) as Hz.
[[nodiscard]] inline float pitch_hz(float semitones) {
	return 440.f * std::exp2((semitones - 69.f) / 12.f);
}

/// @brief The run a resonator's pitch glide moves in: it is voiced again every this many samples.
inline constexpr uint32_t kGlideRun = 16;

/// @return A knob @p k runs of @p runs into a glide from @p from to @p to.
[[nodiscard]] inline float glide_at(float from, float to, uint32_t k, uint32_t runs) {
	return from + ((to - from) * static_cast<float>(k) / static_cast<float>(runs));
}

/// @brief Renders a block of @p frames as one run when nothing is @p moving, else as runs of kGlideRun, the knobs
/// moving linearly to land on their targets at the last: `voice(k, runs)` before run k − 1 (k from 1 to runs),
/// `render(offset, count)` for it.
template <class Voice, class Render>
void glide_runs(bool moving, uint32_t frames, const Voice& voice, const Render& render) {
	if (!moving) {
		render(0U, frames);
		return;
	}
	const uint32_t runs = (frames + kGlideRun - 1) / kGlideRun;
	for (uint32_t r = 0; r < runs; ++r) {
		voice(r + 1, runs);
		const uint32_t at = r * kGlideRun;
		render(at, std::min(kGlideRun, frames - at));
	}
}

/// @brief The knobs every resonator kind shares, as params 0–4 (pitch, structure, brightness, damping, position).
inline constexpr std::array<plugin::FloatParam, 5> kResonatorParams{
    plugin::FloatParam{.id = plugin::ParamId{0},
                       .name = "pitch",
                       .min = 0.f,
                       .max = 127.f,
                       .default_value = 57.f,
                       .scope = plugin::ModScope::Layer},
    plugin::FloatParam{.id = plugin::ParamId{1},
                       .name = "structure",
                       .min = 0.f,
                       .max = 1.f,
                       .default_value = 0.25f,
                       .scope = plugin::ModScope::Layer},
    plugin::FloatParam{.id = plugin::ParamId{2},
                       .name = "brightness",
                       .min = 0.f,
                       .max = 1.f,
                       .default_value = 0.5f,
                       .scope = plugin::ModScope::Layer},
    plugin::FloatParam{.id = plugin::ParamId{3},
                       .name = "damping",
                       .min = 0.f,
                       .max = 1.f,
                       .default_value = 0.5f,
                       .scope = plugin::ModScope::Layer},
    plugin::FloatParam{.id = plugin::ParamId{4},
                       .name = "position",
                       .min = 0.f,
                       .max = 1.f,
                       .default_value = 0.5f,
                       .scope = plugin::ModScope::Layer},
};

/// @brief A kind whose state holds nothing: its params are its host's to keep.
struct NoState {
	bool operator==(const NoState&) const = default;
};
/// @brief NoState's codec: an empty map, any map read.
[[nodiscard]] inline serialization::Value encode_nothing() {
	return serialization::Value::make_map();
}
[[nodiscard]] inline std::expected<void, plugin::StateError> decode_nothing(const serialization::Value& value) {
	if (!value.is_map()) {
		return std::unexpected(plugin::StateError::NotAMap);
	}
	return {};
}

} // namespace deluge::effects::kinds
