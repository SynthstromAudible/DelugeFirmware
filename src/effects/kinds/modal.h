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

#include "dsp/core/vectorize.h"
#include "dsp/float/physical/modal_bank.h"
#include "dsp/float/physical/modal_resonator.h"
#include "dsp/float/physical/voicing.h"
#include "effects/kinds/kind_support.h"
#include "plugin/effect.h"
#include "plugin/instrument.h"
#include "plugin/plugin.h"
#include "plugin/types/mod_space.h"
#include "plugin/types/param.h"
#include "plugin/types/plugin_id.h"
#include "serialization/value.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>

/// @file
/// @brief deluge.fx.modal: a 64-mode fp::ModalResonator as a slot kind, excited by the mono sum of its input, its pitch
/// a param.
namespace deluge::effects::kinds {

/// @brief A 64-mode resonator (MI's modal voicing over fp::ModalResonator, four lanes of 16 modes): the input's mono
/// sum excites it; the spread places its modes between the left and right outputs; dry/wet mixes the input back.
/// @details Its state is the resonator's (no line memory); its block buffers come from the host, Fast. It is voiced
/// once a block, at the block's knobs: a block whose knobs (pitch included) moved glides to them, the resonator ramping
/// its modes' filter terms and gains across the block.
template <class H>
class ModalFx {
	using Kernel = dsp::fp::ModalBank<64>;

public:
	using State = NoState;
	static constexpr plugin::ParamId kPitch{0};
	static constexpr plugin::ParamId kStructure{1};
	static constexpr plugin::ParamId kBrightness{2};
	static constexpr plugin::ParamId kDamping{3};
	static constexpr plugin::ParamId kPosition{4};
	static constexpr plugin::ParamId kSpread{5};

	static constexpr plugin::PluginDescriptor descriptor() {
		return {.id = plugin::PluginId{"deluge.fx.modal"}, .version = 1, .kind = plugin::PluginKind::Effect};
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
		    kResonatorParams[0],
		    kResonatorParams[1],
		    kResonatorParams[2],
		    kResonatorParams[3],
		    kResonatorParams[4],
		    plugin::FloatParam{.id = kSpread,
		                       .name = "spread",
		                       .min = 0.f,
		                       .max = 1.f,
		                       .default_value = 1.f,
		                       .scope = plugin::ModScope::Layer},
		    kDryWet,
		};
		return kParams;
	}

	[[nodiscard]] float value(plugin::ParamId id) const { return values_[id]; }
	[[nodiscard]] const State& state() const { return state_; }
	bool activate(const plugin::Activate& activate, H& host) {
		dsp::fp::voicing::build_tables();
		host_ = &host;
		sample_rate_ = activate.sample_rate;
		max_block_ = activate.max_block;
		scratch_ = static_cast<float*>(
		    host.allocate(std::size_t{3} * max_block_ * sizeof(float), alignof(float), plugin::Placement::Fast));
		if (scratch_ == nullptr) {
			return false;
		}
		resonator_.reset();
		fresh_ = true;
		return true;
	}
	void deactivate() {
		if (host_ != nullptr) {
			host_->free(scratch_);
		}
		scratch_ = nullptr;
	}
	bool set_state(const State& state) {
		state_ = state;
		return true;
	}
	void start_processing() {}
	void stop_processing() {}
	/// Measured on the A9 (docs/dev/a9_dsp_performance.md, "The slot chain (F3a-1)").
	[[nodiscard]] uint32_t cost_per_sample() const { return 1180; }

	plugin::Status process(plugin::EffectBlock& block) {
		values_.take(block.events);
		if (block.frames == 0) {
			return plugin::Status::Continue; // a params flush: the values, nothing rendered, the glide kept for the
			                                 // next block
		}
		const uint32_t n = block.frames;
		const std::span<float> dry_left{scratch_, n};
		const std::span<float> dry_right{scratch_ + max_block_, n};
		const std::span<float> in{scratch_ + (2 * max_block_), n};
		DELUGE_VECTORIZE_FLOAT_LOOP
		for (uint32_t i = 0; i < n; ++i) {
			dry_left[i] = block.left[i];
			dry_right[i] = block.right[i];
			in[i] = (block.left[i] + block.right[i]) * 0.5f;
		}
		const float input_peak = block_peak(dry_left, dry_right);
		const Knobs target{values_[kPitch],   values_[kStructure], values_[kBrightness],
		                   values_[kDamping], values_[kPosition],  values_[kSpread]};
		// Voiced once a block (once a piece of the resonator's block), at its knobs: a change glides across the block,
		// each piece to the knobs at its end; the first voicing takes at once
		const Knobs from = knobs_;
		const bool moving = !fresh_ && target != knobs_;
		if (fresh_) {
			voice(target, dsp::fp::TermChange::JUMP);
			fresh_ = false;
		}
		constexpr uint32_t kPiece = dsp::fp::ModalResonator::kMaxBlock;
		const uint32_t pieces = (n + kPiece - 1) / kPiece;
		for (uint32_t p = 0; p < pieces; ++p) {
			if (moving) {
				voice(p + 1 == pieces ? target : Knobs::between(from, target, p + 1, pieces),
				      dsp::fp::TermChange::GLIDE);
			}
			const uint32_t at = p * kPiece;
			const uint32_t count = std::min(kPiece, n - at);
			resonator_.render_block(in.subspan(at, count), block.left.subspan(at, count),
			                        block.right.subspan(at, count));
		}
		knobs_ = target;
		mix_.start(values_[plugin::kDryWetParam], n);
		for (uint32_t i = 0; i < n; ++i) {
			block.left[i] = mix_(dry_left[i], block.left[i], i);
			block.right[i] = mix_(dry_right[i], block.right[i], i);
		}
		const plugin::Status status = settle(block, input_peak, 1e-5f);
		if (status == plugin::Status::Sleep) {
			resonator_.reset();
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
		float spread = 0.f;
		bool operator==(const Knobs&) const = default;
		/// @return @p from moved @p k of @p parts towards @p to, knob by knob.
		[[nodiscard]] static Knobs between(const Knobs& from, const Knobs& to, uint32_t k, uint32_t parts) {
			return {
			    glide_at(from.pitch, to.pitch, k, parts),           glide_at(from.structure, to.structure, k, parts),
			    glide_at(from.brightness, to.brightness, k, parts), glide_at(from.damping, to.damping, k, parts),
			    glide_at(from.position, to.position, k, parts),     glide_at(from.spread, to.spread, k, parts)};
		}
	};

	void voice(const Knobs& knobs, dsp::fp::TermChange change) {
		Kernel::Settings s{};
		dsp::fp::voicing::modal_voicing<64>({.sample_rate = sample_rate_,
		                                     .frequency_hz = pitch_hz(knobs.pitch),
		                                     .structure = knobs.structure,
		                                     .brightness = knobs.brightness,
		                                     .damping = knobs.damping,
		                                     .position = knobs.position,
		                                     .spread = knobs.spread,
		                                     .resolution = 64},
		                                    s);
		std::array<dsp::fp::ModalBank<16>::Settings, 4> lanes{};
		dsp::fp::voicing::deinterleave_modes<16>(s, lanes);
		resonator_.configure(lanes, change);
	}

	H* host_ = nullptr;
	State state_;
	ParamValues<7> values_{params()};
	float sample_rate_ = 44100.f;
	uint32_t max_block_ = 0;
	float* scratch_ = nullptr;
	bool fresh_ = true;
	Knobs knobs_{};
	dsp::fp::ModalResonator resonator_;
	DryWet mix_;
};

} // namespace deluge::effects::kinds
