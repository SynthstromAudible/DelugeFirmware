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

#include "dsp/core/pack_f32.h"
#include "dsp/core/sample.h"
#include "dsp/float/math/detail.h"
#include "dsp/float/math/exp2_fast.h"
#include "dsp/float/physical/fir_string.h"
#include "effects/kinds/kind_support.h"
#include "plugin/effect.h"
#include "plugin/instrument.h"
#include "plugin/plugin.h"
#include "plugin/types/mod_space.h"
#include "plugin/types/param.h"
#include "plugin/types/param_mapping.h"
#include "plugin/types/plugin_id.h"
#include "serialization/value.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <numbers>
#include <span>
#include <string_view>

/// @file
/// @brief deluge.fx.sympathetic: eight strings a layer's voices all excite, tuned by a root and an interval set, as a
/// sitar's tarabs or a tanpura ring with everything played.
namespace deluge::effects::kinds {

/// @brief Eight fp::FirStrings with no dampers, excited by the input's mono sum times the coupling, tuned to the root
/// plus a tuning's intervals; their sum, even strings left and odd right, times the level, through the soft clip, is
/// added to the dry input.
/// @details The lines (eight of FirString's) come from the host, Large: the bank is once per layer. Each string's loop
/// gain falls 60 dB in the decay at its own period; the strings glide to a moved root or tuning across the next block
/// (FirString's glide), the level ramps across it, the coupling, decay and brightness take each block's value. A
/// fresh instance, and one woken from Sleep, starts its strings at once with nothing written: the host's memory is
/// never heard. For a drone that follows the playing, set the pitch to 0 and cable the layer's lowest held note into
/// it at full depth (a cable adds to the param).
template <class H>
class SympatheticFx {
	using String = dsp::fp::FirString<true>;
	using P = dsp::Pack<dsp::f32, 4>;

public:
	using State = NoState;
	static constexpr std::size_t kStrings = 8;
	static constexpr plugin::ParamId kPitch{0};
	static constexpr plugin::ParamId kTuning{1};
	static constexpr plugin::ParamId kCoupling{2};
	static constexpr plugin::ParamId kDecay{3};
	static constexpr plugin::ParamId kBrightness{4};
	static constexpr plugin::ParamId kLevel{5};
	/// The tunings' names, in their steps' order.
	static constexpr std::array<std::string_view, 5> kTunings{"Octaves", "Fifths", "Major", "Minor", "Scale"};
	/// Each tuning's strings, semitones from the root (Octaves' second four 5 cents sharp, for their beating).
	static constexpr std::array<std::array<float, kStrings>, kTunings.size()> kIntervals{{
	    {-12.f, 0.f, 12.f, 24.f, -11.95f, 0.05f, 12.05f, 24.05f},
	    {-12.f, -5.f, 0.f, 7.f, 12.f, 19.f, 24.f, 31.f},
	    {0.f, 4.f, 7.f, 12.f, 16.f, 19.f, 24.f, 28.f},
	    {0.f, 3.f, 7.f, 12.f, 15.f, 19.f, 24.f, 27.f},
	    {0.f, 2.f, 4.f, 5.f, 7.f, 9.f, 11.f, 12.f},
	}};
	static constexpr float kDriveScale = 0.1f; ///< The input into each string at coupling 1.

	/// @return String @p string's interval in tuning @p tuning (the last tuning past the end).
	[[nodiscard]] static float interval(uint32_t tuning, std::size_t string) {
		return kIntervals[std::min<std::size_t>(tuning, kIntervals.size() - 1)][string];
	}

	static constexpr plugin::PluginDescriptor descriptor() {
		return {.id = plugin::PluginId{"deluge.fx.sympathetic"}, .version = 1, .kind = plugin::PluginKind::Effect};
	}
	static serialization::Value encode(const State& /*state*/, const plugin::CodecContext& /*context*/) {
		return encode_nothing();
	}
	static std::expected<void, plugin::StateError> decode(const serialization::Value& value, State& /*out*/,
	                                                      const plugin::CodecContext& /*context*/) {
		return decode_nothing(value);
	}
	static std::span<const plugin::FloatParam> params() {
		static constexpr std::array<plugin::FloatParam, 6> kParams{{
		    {.id = kPitch, .name = "pitch", .max = 127.f, .default_value = 50.f, .scope = plugin::ModScope::Layer},
		    {.id = kTuning,
		     .name = "tuning",
		     .max = static_cast<float>(kTunings.size() - 1),
		     .default_value = 1.f,
		     .flags = plugin::ParamFlags{plugin::ParamFlag::Stepped} | plugin::ParamFlag::Enum,
		     .scope = plugin::ModScope::Layer,
		     .choices = kTunings},
		    {.id = kCoupling, .name = "coupling", .default_value = 0.4f, .scope = plugin::ModScope::Layer},
		    {.id = kDecay,
		     .name = "decay",
		     .min = 0.5f,
		     .max = 30.f,
		     .default_value = 8.f,
		     .space = plugin::ModSpace::Log,
		     .scope = plugin::ModScope::Layer},
		    {.id = kBrightness, .name = "brightness", .default_value = 0.5f, .scope = plugin::ModScope::Layer},
		    {.id = kLevel, .name = "level", .default_value = 0.5f, .scope = plugin::ModScope::Layer},
		}};
		return kParams;
	}
	[[nodiscard]] float value(plugin::ParamId id) const { return values_[id]; }
	[[nodiscard]] const State& state() const { return state_; }

	/// @brief The strings' voicing: each one's frequency (cycles a sample) and loop gain.
	struct Voicing {
		alignas(16) std::array<float, kStrings> frequencies;
		alignas(16) std::array<float, kStrings> gains;
	};

	/// @brief Each string's frequency (cycles a sample) for @p tuning at @p root, and its loop gain: a pass that falls
	/// 60 dB in @p decay samples at its period (clamped as the string clamps it), divided by what the damping FIR
	/// [b, 1 − 2b, b] (@p b) takes from the fundamental each pass, 1 − 2b(1 − cos 2πf), so the fundamental's T60 is
	/// the decay at any pitch and brightness; at most the string's 0.9999. Four strings a pack through the fast exp2
	/// (4e-6 relative: well inside a cent), no libm in the block.
	/// @return The strings' frequencies and loop gains.
	[[nodiscard]] Voicing voice(uint32_t tuning, float root, float decay, float b) const {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		Voicing out{};
		constexpr float kLog2Of1000 = 9.965784f; // 3·log2(10)
		const auto& intervals = kIntervals[std::min<std::size_t>(tuning, kIntervals.size() - 1)];
		const P semitones{root - 69.f};
		const P hz{440.f / sample_rate_};
		const P per_period{-kLog2Of1000 / std::max(decay, 1.f)};
		for (std::size_t s = 0; s < kStrings; s += 4) {
			const P frequency = hz * dsp::fp::exp2_fast((semitones + P::load(&intervals[s])) * P{1.f / 12.f});
			const P period =
			    dsp::clamp_lanes(reciprocal(max(frequency, P{1e-6f})), 6.f, static_cast<float>(String::kLength - 8));
			frequency.store(&out.frequencies[s]);
			// 1 − cos x to x⁶ (x = 2πf ≤ π/3 at the shortest period: 3e-5 off at most)
			const P x = P{2.f * std::numbers::pi_v<float>} * reciprocal(period);
			const P x2 = x * x;
			const P one_less_cos = x2 * (P{0.5f} - (x2 * (P{1.f / 24.f} - (x2 * P{1.f / 720.f}))));
			const P damping = P{1.f} - (P{2.f * b} * one_less_cos);
			const P gain = dsp::fp::exp2_fast(per_period * period) * reciprocal(damping);
			dsp::clamp_lanes(gain, 0.f, 0.9999f).store(&out.gains[s]);
		}
		return out;
	}

	bool activate(const plugin::Activate& activate, H& host) {
		host_ = &host;
		sample_rate_ = activate.sample_rate;
		max_block_ = activate.max_block;
		lines_ = static_cast<float*>(
		    host.allocate(kStrings * String::kLineFloats * sizeof(float), 16, plugin::Placement::Large));
		scratch_ = static_cast<float*>(
		    host.allocate(std::size_t{4} * max_block_ * sizeof(float), 16, plugin::Placement::Fast));
		if (lines_ == nullptr || scratch_ == nullptr) {
			deactivate();
			return false;
		}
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
	}
	bool set_state(const State& state) {
		state_ = state;
		return true;
	}
	void start_processing() {}
	void stop_processing() {}
	/// The held cost at a 128 block on the A9 (fp_sympathetic, 406.9 cycles a frame; gliding 544.2): docs/dev/
	/// a9_dsp_performance.md, "The sympathetic strings slot".
	[[nodiscard]] uint32_t cost_per_sample() const { return 410; }

	plugin::Status process(plugin::EffectBlock& block) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		values_.take(block.events);
		if (block.frames == 0) {
			return plugin::Status::Continue; // a params flush: the values, nothing rendered
		}
		const uint32_t n = block.frames;
		const float input_peak = block_peak(block.left, block.right);
		float* drive = scratch_;
		float* rung = scratch_ + max_block_;
		float* wet_left = scratch_ + (2 * max_block_);
		float* wet_right = scratch_ + (3 * max_block_);
		const float coupling = values_[kCoupling] * kDriveScale * 0.5f;
		const uint32_t groups = n & ~uint32_t{3};
		{
			const P k{coupling};
			for (uint32_t i = 0; i < groups; i += 4) {
				((P::load(&block.left[i]) + P::load(&block.right[i])) * k).store(drive + i);
			}
#pragma clang loop vectorize(disable) interleave(disable) // the tail: at most three frames
			for (uint32_t i = groups; i < n; ++i) {
				drive[i] = (block.left[i] + block.right[i]) * coupling;
			}
		}
		const float root = values_[kPitch];
		const auto tuning = static_cast<uint32_t>(std::lround(values_[kTuning]));
		const float b = (1.f - values_[kBrightness]) * 0.25f; // the FIR's b: 0.25 the darkest
		const Voicing voicing = voice(tuning, root, values_[kDecay] * sample_rate_, b);
		for (std::size_t s = 0; s < kStrings; ++s) {
			const float frequency = voicing.frequencies[s];
			if (fresh_) {
				states_[s] = String::start(frequency);
			}
			String string{
			    std::span<float, String::kLineFloats>{lines_ + (s * String::kLineFloats), String::kLineFloats},
			    states_[s]};
			string.set_tone(voicing.gains[s], b);
			if (!fresh_) {
				string.glide_to(frequency);
			}
			// The first string of each side renders straight into its sum; the rest add theirs
			float* wet = s % 2 == 0 ? wet_left : wet_right;
			if (s < 2) {
				string.render(drive, wet, n);
				continue;
			}
			string.render(drive, rung, n);
			for (uint32_t i = 0; i < groups; i += 4) {
				(P::load(wet + i) + P::load(rung + i)).store(wet + i);
			}
#pragma clang loop vectorize(disable) interleave(disable) // the tail: at most three frames
			for (uint32_t i = groups; i < n; ++i) {
				wet[i] = wet[i] + rung[i];
			}
		}
		const bool starting = fresh_;
		fresh_ = false;
		// The level ramps across the block from where the last ended (a fresh bank, silent, starts at it: no ramp from
		// a stale level); the wet path's soft clip bounds a held note's bloom at a long decay
		const float level = values_[kLevel];
		if (starting) {
			level_ = level;
		}
		const float step = (level - level_) / static_cast<float>(n);
		{
			// The ramp a vector across the groups: no scalar-to-vector move per group (an A9 stall)
			alignas(16) static constexpr std::array<float, 4> kOffsets{1.f, 2.f, 3.f, 4.f};
			P at = P{level_} + (P{step} * P::load(kOffsets.data()));
			const P advance{step * 4.f};
			for (uint32_t i = 0; i < groups; i += 4) {
				(P::load(&block.left[i]) + dsp::fp::detail::soft_clip(P::load(wet_left + i) * at))
				    .store(&block.left[i]);
				(P::load(&block.right[i]) + dsp::fp::detail::soft_clip(P::load(wet_right + i) * at))
				    .store(&block.right[i]);
				at = at + advance;
			}
#pragma clang loop vectorize(disable) interleave(disable) // the tail: at most three frames
			for (uint32_t i = groups; i < n; ++i) {
				const float g = level_ + (step * static_cast<float>(i + 1));
				block.left[i] = block.left[i] + dsp::fp::detail::soft_clip(wet_left[i] * g);
				block.right[i] = block.right[i] + dsp::fp::detail::soft_clip(wet_right[i] * g);
			}
		}
		level_ = level;
		const plugin::Status status = settle(block, input_peak, 1e-5f);
		if (status == plugin::Status::Sleep) {
			fresh_ = true; // woken, the strings start afresh: their lines read as silence until written
		}
		return status;
	}

private:
	H* host_ = nullptr;
	State state_{};
	ParamValues<6> values_{params()};
	float sample_rate_ = 48000.f;
	uint32_t max_block_ = 0;
	float* lines_ = nullptr;
	float* scratch_ = nullptr;
	std::array<dsp::fp::FirStringState, kStrings> states_{};
	float level_ = 0.5f; ///< The level the last block ended at.
	bool fresh_ = true;  ///< The next block starts the strings at once.
};

} // namespace deluge::effects::kinds
