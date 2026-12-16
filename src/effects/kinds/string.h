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

#include "dsp/core/mono.h"
#include "dsp/float/delay/delay_line.h"
#include "dsp/float/physical/string.h"
#include "dsp/float/physical/voicing.h"
#include "effects/kinds/kind_support.h"
#include "plugin/effect.h"
#include "plugin/instrument.h"
#include "plugin/plugin.h"
#include "plugin/types/param.h"
#include "plugin/types/plugin_id.h"
#include "serialization/value.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>

/// @file
/// @brief deluge.fx.string: fp::String as a slot kind, excited by the mono sum of its input, its pitch a param.
namespace deluge::effects::kinds {

/// @brief A Karplus-Strong string (MI's string voicing over fp::String): the input's mono sum excites it; its out and
/// aux are the left and right outputs; dry/wet mixes the input back.
/// @details Its lines (the string's, long enough for 20 Hz at the activated rate, and the stiffness allpass's) come
/// from the host, Large; its block buffers Fast. A pitch change is voiced in kGlideRun-sample runs across the next
/// block; the other knobs are voiced once a block (the kernel ramps its period and filters within a block). The
/// dispersion noise is a seeded xorshift, used only by DISPERSION voicings.
template <class H>
class StringFx {
	using Kernel = dsp::fp::String<dsp::fp::delay::Layout::CONTIGUOUS>;

public:
	using State = NoState;
	static constexpr plugin::ParamId kPitch{0};
	static constexpr plugin::ParamId kStructure{1};
	static constexpr plugin::ParamId kBrightness{2};
	static constexpr plugin::ParamId kDamping{3};
	static constexpr plugin::ParamId kPosition{4};
	static constexpr uint32_t kStretchLength = 256;
	/// The lowest pitch the string's line holds a period of, Hz.
	static constexpr float kLowestHz = 20.f;

	/// @return The string's line length at @p sample_rate: the power of two holding a period at kLowestHz.
	[[nodiscard]] static constexpr uint32_t line_length(float sample_rate) {
		const auto period = static_cast<uint32_t>(sample_rate / kLowestHz) + 8;
		return std::bit_ceil(std::max<uint32_t>(period, 16));
	}

	static constexpr plugin::PluginDescriptor descriptor() {
		return {.id = plugin::PluginId{"deluge.fx.string"}, .version = 1, .kind = plugin::PluginKind::Effect};
	}
	static serialization::Value encode(const State& /*state*/, const plugin::CodecContext& /*context*/) {
		return encode_nothing();
	}
	static std::expected<void, plugin::StateError> decode(const serialization::Value& value, State& /*out*/,
	                                                      const plugin::CodecContext& /*context*/) {
		return decode_nothing(value);
	}
	static std::span<const plugin::FloatParam> params() {
		static constexpr std::array<plugin::FloatParam, 6> kParams{kResonatorParams[0], kResonatorParams[1],
		                                                           kResonatorParams[2], kResonatorParams[3],
		                                                           kResonatorParams[4], kDryWet};
		return kParams;
	}

	[[nodiscard]] float value(plugin::ParamId id) const { return values_[id]; }
	[[nodiscard]] const State& state() const { return state_; }
	bool activate(const plugin::Activate& activate, H& host) {
		dsp::fp::voicing::build_tables();
		host_ = &host;
		sample_rate_ = activate.sample_rate;
		line_ = line_length(activate.sample_rate);
		const std::size_t string_floats =
		    dsp::fp::delay::storage_size<dsp::fp::delay::Layout::CONTIGUOUS, float>(line_);
		const std::size_t stretch_floats =
		    dsp::fp::delay::storage_size<dsp::fp::delay::Layout::CONTIGUOUS, float>(kStretchLength);
		lines_ = static_cast<float*>(
		    host.allocate((string_floats + stretch_floats) * sizeof(float), alignof(float), plugin::Placement::Large));
		max_block_ = activate.max_block;
		scratch_ = static_cast<float*>(
		    host.allocate(std::size_t{4} * max_block_ * sizeof(float), alignof(float), plugin::Placement::Fast));
		if (lines_ == nullptr || scratch_ == nullptr) {
			deactivate();
			return false;
		}
		mono_.set_memory({.string = {.data = lines_, .length = line_},
		                  .stretch = {.data = lines_ + string_floats, .length = kStretchLength}});
		mono_.reset();
		fresh_ = true;
		return true;
	}
	void deactivate() {
		if (host_ != nullptr) {
			host_->free(lines_);
			host_->free(scratch_);
		}
		lines_ = nullptr;
		scratch_ = nullptr;
		mono_.set_memory({});
	}
	bool set_state(const State& state) {
		state_ = state;
		return true;
	}
	void start_processing() {}
	void stop_processing() {}
	/// Measured on the A9 (docs/dev/a9_dsp_performance.md, "The slot chain (F3a-1)").
	[[nodiscard]] uint32_t cost_per_sample() const { return 540; }

	plugin::Status process(plugin::EffectBlock& block) {
		values_.take(block.events);
		if (block.frames == 0) {
			return plugin::Status::Continue; // a params flush: the values, nothing rendered, the glide kept for the
			                                 // next block
		}
		const uint32_t n = block.frames;
		const std::span<float> dry_left{scratch_, n};
		const std::span<float> dry_right{scratch_ + max_block_, n};
		const std::span<float> excitation{scratch_ + (2 * max_block_), n};
		const std::span<float> noise{scratch_ + (3 * max_block_), n};
		for (uint32_t i = 0; i < n; ++i) {
			dry_left[i] = block.left[i];
			dry_right[i] = block.right[i];
			excitation[i] = (block.left[i] + block.right[i]) * 0.5f;
			noise[i] = next_noise();
		}
		const float input_peak = block_peak(dry_left, dry_right);
		const Knobs target{values_[kPitch], values_[kStructure], values_[kBrightness], values_[kDamping],
		                   values_[kPosition]};
		if (fresh_) {
			knobs_ = target;
			voice(knobs_);
			fresh_ = false;
		}
		const Knobs from = knobs_;
		// Every knob glides: in runs whenever any moved this block
		glide_runs(
		    from != target, n, [&](uint32_t k, uint32_t runs) { voice(Knobs::between(from, target, k, runs)); },
		    [&](uint32_t at, uint32_t count) {
			    mono_.render_block(excitation.subspan(at, count), noise.subspan(at, count),
			                       block.left.subspan(at, count), block.right.subspan(at, count));
		    });
		knobs_ = target;
		mix_.start(values_[plugin::kDryWetParam], n);
		for (uint32_t i = 0; i < n; ++i) {
			block.left[i] = mix_(dry_left[i], block.left[i], i);
			block.right[i] = mix_(dry_right[i], block.right[i], i);
		}
		const plugin::Status status = settle(block, input_peak, 1e-5f);
		if (status == plugin::Status::Sleep) {
			mono_.reset();
		}
		return status;
	}

private:
	/// What a block voices the kernel from: the pitch and the knobs.
	struct Knobs {
		float pitch = 0.f;
		float structure = 0.f;
		float brightness = 0.f;
		float damping = 0.f;
		float position = 0.f;
		bool operator==(const Knobs&) const = default;
		/// @return @p from moved @p k runs of @p runs towards @p to, knob by knob.
		[[nodiscard]] static Knobs between(const Knobs& from, const Knobs& to, uint32_t k, uint32_t runs) {
			return {glide_at(from.pitch, to.pitch, k, runs), glide_at(from.structure, to.structure, k, runs),
			        glide_at(from.brightness, to.brightness, k, runs), glide_at(from.damping, to.damping, k, runs),
			        glide_at(from.position, to.position, k, runs)};
		}
	};

	void voice(const Knobs& knobs) {
		Kernel::Settings s{};
		s.line_length = static_cast<float>(line_);
		dsp::fp::voicing::string_voicing({.sample_rate = sample_rate_,
		                                  .frequency_hz = pitch_hz(knobs.pitch),
		                                  .structure = knobs.structure,
		                                  .brightness = knobs.brightness,
		                                  .damping = knobs.damping,
		                                  .position = knobs.position},
		                                 s);
		mono_.configure(s);
	}

	/// The dispersion noise in ±1: a 32-bit xorshift.
	float next_noise() {
		noise_ ^= noise_ << 13U;
		noise_ ^= noise_ >> 17U;
		noise_ ^= noise_ << 5U;
		return static_cast<float>(static_cast<int32_t>(noise_)) * 0x1p-31F;
	}

	H* host_ = nullptr;
	State state_;
	ParamValues<6> values_{params()};
	float sample_rate_ = 44100.f;
	uint32_t line_ = 0;
	uint32_t max_block_ = 0;
	float* lines_ = nullptr;
	float* scratch_ = nullptr;
	bool fresh_ = true;
	Knobs knobs_{};
	uint32_t noise_ = 1;
	dsp::Mono<Kernel> mono_;
	DryWet mix_;
};

} // namespace deluge::effects::kinds
