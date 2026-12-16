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

/// @file
/// @brief Test-local references for the RMS feedback compressor.
///
/// @ref compressor_reference::ReferenceRmsFeedbackCompressor is the legacy compressor copied verbatim, line for line,
/// on the legacy one-pole section and antialiased tanh (reference_filters.h); it adds only `view()`. Its level
/// measurement keeps two defects: the block's sum of squares wraps in 32 bits on a loud block (a negative sum makes
/// the level NaN), and `std::abs` of a detector output of exactly INT32_MIN is undefined. Clang, on the target and the
/// host, takes the larger of the two magnitudes unsigned, so INT32_MIN measures 2^31 there, but nothing guarantees it.
/// Its channel gains wrap past 32 (a volume above unity at a gain near 31): the ramp's sum is a plain signed `+=`.
/// The two functions are marked @ref DELUGE_REFERENCE_LEGACY_ARITHMETIC.
///
/// @ref compressor_reference::FixedReferenceRmsFeedbackCompressor is the firmware compressor, on the one-pole and
/// antialiased tanh kernels, with those two defects fixed and a third: the legacy channel gains wrap past 32 (a volume
/// above unity at a gain near 31), where the fixed one holds them at the 5.26 rail. What a rewrite must match bit for
/// bit.

#pragma once

#include "definitions_cxx.hpp" // kSampleRate
#include "dsp/core/kernel.h"   // EmptyBlock
#include "dsp/core/stereo_sample.h"
#include "dsp/core/types.h"
#include "dsp/core/wrapping.h"
#include "dsp/fixed/dynamics/compressor_kernel.h"
#include "dsp/fixed/dynamics/rms_feedback_compressor.h" // CompressorKnobs, RmsFeedbackCompressor::View
#include "dsp/fixed/filter/one_pole.h"
#include "dsp/fixed/shaping/antialiased_tanh.h"
#include "raw_frame.h"
#include "raw_shaping.h"
#include "raw_words.h"
#include "reference_filters.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <span>
#include <type_traits>

namespace compressor_reference {

using deluge::dsp::fixed::CompressorKnobs;
using deluge::dsp::test::RawFrame;
using filters_reference::Digest;
using filters_reference::ReferenceAntialiasedTanh;
using filters_reference::ReferenceOnePole;

/// @brief The compressor between blocks, as the firmware's compressor and both references report it.
using View = deluge::dsp::fixed::RmsFeedbackCompressor::View;

/// @brief The scratch a compressor needs to blend: distinct from the block and at least as long.
using CompressorScratch = std::span<RawFrame>;

namespace detail {

/// 1 - 1/ratio at knob @p ratio: 0.5 to 1.
[[nodiscard]] inline float ratio_fraction(int32_t ratio) {
	return 0.5f + (static_cast<float>(ratio) / kOneQ31f) / 2;
}

[[nodiscard]] inline float compressor_attack_ms(int32_t attack) {
	return 0.5 + (std::exp(2 * static_cast<float>(attack) / kOneQ31f) - 1) * 10;
}

[[nodiscard]] inline float compressor_release_ms(int32_t release) {
	return 50 + (std::exp(2 * static_cast<float>(release) / kOneQ31f) - 1) * 50;
}

[[nodiscard]] inline float compressor_sidechain_hz(int32_t sidechain_hpf) {
	return (std::exp(1.5 * static_cast<float>(sidechain_hpf) / kOneQ31f) - 1) * 30;
}

} // namespace detail

/// @brief The legacy RMS feedback compressor, copied: its level detector's high-pass on the legacy one-pole, its output
/// saturation on the legacy antialiased tanh, seeded from the first frame of the first block after a reset.
class ReferenceRmsFeedbackCompressor {
public:
	/// @brief A compressor at the default knobs, fully wet, with no gain reduction.
	ReferenceRmsFeedbackCompressor() {
		setAttack(configured_.attack.raw());
		setRelease(configured_.release.raw());
		set_threshold(configured_.threshold.raw());
		setRatio(configured_.ratio.raw());
		setSidechain(configured_.sidechain_hpf.raw());
		setBlend(configured_.blend.raw());
	}

	/// @brief Takes @p knobs, recomputing only when they changed.
	void configure(const CompressorKnobs& knobs) {
		if (knobs == configured_) {
			return;
		}
		setAttack(knobs.attack.raw());
		setRelease(knobs.release.raw());
		if (knobs.threshold != configured_.threshold) {
			set_threshold(knobs.threshold.raw());
		}
		setRatio(knobs.ratio.raw());
		setSidechain(knobs.sidechain_hpf.raw());
		setBlend(knobs.blend.raw());
		configured_ = knobs;
	}

	/// @brief The threshold this block renders with, from a knob position (Q31 of the knob's travel).
	void set_threshold(int32_t threshold) {
		threshold_knob_ = threshold;
		threshold_ = 1 - 0.8f * (static_cast<float>(threshold_knob_) / kOneQ31f);
	}

	/// @brief Makeup gain in nepers at no reduction.
	void set_base_gain(float base_gain) { base_gain_ = base_gain; }

	/// @brief No gain reduction at the start of the next block, and the saturation seeded again.
	void reset() {
		reduction_envelope_ = 0;
		makeup_ = 0;
		mean_ = 0;
		seeded_ = false;
	}

	/// @brief Compresses @p block in place.
	/// @param volume_l, volume_r The channels' linear gain, 4.27 signed.
	/// @param final_volume The peak-to-peak volume scale, 3.29.
	/// @param scratch Holds the block as it came in, for the blend; read only when the blend is below fully wet.
	DELUGE_REFERENCE_LEGACY_ARITHMETIC void render(std::span<RawFrame> block, int32_t volume_l, int32_t volume_r,
	                                               int32_t final_volume, CompressorScratch scratch) {
		if (wet_ != kOneQ31) {
			std::ranges::copy(block, scratch.begin());
		}

		if (!seeded_) {
			// The first sample interpolates against the block's own start rather than against silence.
			saturation_[0] = ReferenceAntialiasedTanh{kSaturation, static_cast<uint32_t>(lshift_and_saturate_unknown(
			                                                           block[0].l, static_cast<uint8_t>(kSaturation)))
			                                                           + ReferenceAntialiasedTanh::kSilent};
			saturation_[1] = ReferenceAntialiasedTanh{kSaturation, static_cast<uint32_t>(lshift_and_saturate_unknown(
			                                                           block[0].r, static_cast<uint8_t>(kSaturation)))
			                                                           + ReferenceAntialiasedTanh::kSilent};
			seeded_ = true;
		}
		// Every block, since the song volume may have changed.
		const float threshold = updateMakeup(static_cast<float>(block.size()), final_volume);

		const float over = std::max<float>(0, (log_rms_ - threshold));

		reduction_envelope_ = runEnvelope(reduction_envelope_, over, static_cast<float>(block.size()));

		const float reduction = -reduction_envelope_ * fraction_;

		const float gain_nepers = base_gain_ + makeup_ + reduction;

		float gain = std::exp(gain_nepers);
		gain = std::min<float>(gain, 31);

		const float final_volume_l = gain * static_cast<float>(volume_l >> 9);
		const float final_volume_r = gain * static_cast<float>(volume_r >> 9);

		const int32_t increment_l =
		    static_cast<int32_t>((final_volume_l - (current_volume_l_ >> 8)) / static_cast<float>(block.size())) << 8;
		const int32_t increment_r =
		    static_cast<int32_t>((final_volume_r - (current_volume_r_ >> 8)) / static_cast<float>(block.size())) << 8;

		for (std::size_t i = 0; i < block.size(); i++) {
			RawFrame& sample = block[i];
			current_volume_l_ += increment_l;
			current_volume_r_ += increment_r;

			sample.l = multiply_32x32_rshift32(sample.l, current_volume_l_) << 4;
			sample.l = saturation_[0].render(sample.l);

			sample.r = multiply_32x32_rshift32(sample.r, current_volume_r_) << 4;
			sample.r = saturation_[1].render(sample.r);

			if (wet_ != kOneQ31) {
				sample.l = multiply_32x32_rshift32(sample.l, wet_);
				sample.l = multiply_accumulate_32x32_rshift32_rounded(sample.l, scratch[i].l, dry_);
				sample.l <<= 1;
				sample.r = multiply_32x32_rshift32(sample.r, wet_);
				sample.r = multiply_accumulate_32x32_rshift32_rounded(sample.r, scratch[i].r, dry_);
				sample.r <<= 1;
			}
		}

		gain_reduction_ = static_cast<uint8_t>(std::clamp<int32_t>(static_cast<int32_t>(-(reduction) * 4 * 4), 0, 127));
		log_rms_ = measureLevel(block);
	}

	/// @brief render at neutral channel gain, with @p final_volume (3.29) scaled.
	void render_volume_neutral(std::span<RawFrame> block, int32_t final_volume, CompressorScratch scratch) {
		render(block, 1 << 27, 1 << 27, final_volume >> 3, scratch);
	}

	/// @return The last block's gain reduction for the LEDs.
	[[nodiscard]] uint8_t gain_reduction() const { return gain_reduction_; }

	/// @return Whether the saturation has been seeded since the last reset.
	[[nodiscard]] bool seeded() const { return seeded_; }
	/// @return The output saturation, left then right.
	[[nodiscard]] const std::array<ReferenceAntialiasedTanh, 2>& saturation() const { return saturation_; }
	/// @return The detector's high-pass, left then right.
	[[nodiscard]] const std::array<ReferenceOnePole, 2>& detector() const { return detector_; }

	/// @brief The compressor between blocks, read-only: every member, as the firmware's @ref View holds it.
	[[nodiscard]] View view() const {
		return {
		    .configured = configured_,
		    .attack_rate = attack_rate_,
		    .release_rate = release_rate_,
		    .fraction = fraction_,
		    .makeup = makeup_,
		    .threshold = threshold_,
		    .detector_moveability = deluge::dsp::Q<31>::from_raw(detector_moveability_),
		    .reduction_envelope = reduction_envelope_,
		    .current_volume_l = deluge::dsp::Q<26>::from_raw(current_volume_l_),
		    .current_volume_r = deluge::dsp::Q<26>::from_raw(current_volume_r_),
		    .log_rms = log_rms_,
		    .mean = mean_,
		    .saturation_drive = saturation_[0].drive(),
		    .saturation_l = {.position = saturation_[0].previous()},
		    .saturation_r = {.position = saturation_[1].previous()},
		    .seeded = seeded_,
		    .detector_l = {.z = deluge::dsp::Q<31>::from_raw(detector_[0].memory())},
		    .detector_r = {.z = deluge::dsp::Q<31>::from_raw(detector_[1].memory())},
		    .attack_ms = attack_ms_,
		    .release_ms = release_ms_,
		    .base_gain = base_gain_,
		    .threshold_knob = deluge::dsp::Q<31>::from_raw(threshold_knob_),
		    .dry = deluge::dsp::Q<31>::from_raw(dry_),
		    .wet = deluge::dsp::Q<31>::from_raw(wet_),
		    .gain_reduction = gain_reduction_,
		};
	}

private:
	static constexpr uint32_t kSaturation = 3;

	void setAttack(int32_t attack) {
		attack_ms_ = detail::compressor_attack_ms(attack);
		attack_rate_ = (-1000.0f / kSampleRate) / attack_ms_;
	}

	void setRelease(int32_t release) {
		release_ms_ = detail::compressor_release_ms(release);
		release_rate_ = (-1000.0f / kSampleRate) / release_ms_;
	}

	void setRatio(int32_t ratio) { fraction_ = detail::ratio_fraction(ratio); }

	void setSidechain(int32_t sidechain_hpf) {
		const float fc = detail::compressor_sidechain_hz(sidechain_hpf) / static_cast<float>(kSampleRate);
		const float wc = fc / (1 + fc);
		detector_moveability_ = static_cast<int32_t>(wc * static_cast<float>(kOneQ31));
	}

	void setBlend(int32_t blend) {
		dry_ = kOneQ31 - blend;
		wet_ = blend;
	}

	float updateMakeup(float num_samples, int32_t final_volume) {
		const float song_volume = logf(final_volume + 1e-10);

		const float threshold = song_volume * threshold_;
		const float last = makeup_;
		makeup_ = std::max<float>((song_volume - threshold - 1) * fraction_, 0);
		makeup_ = runEnvelope(last, makeup_, num_samples);
		return threshold;
	}

	[[nodiscard]] float runEnvelope(float current, float desired, float num_samples) const {
		if (desired > current) {
			return desired + std::exp(attack_rate_ * num_samples) * (current - desired);
		}
		return desired + std::exp(release_rate_ * num_samples) * (current - desired);
	}

	DELUGE_REFERENCE_LEGACY_ARITHMETIC float measureLevel(std::span<const RawFrame> block) {
		int32_t sum = 0;
		const float last_mean = mean_;

		for (const RawFrame sample : block) {
			const int32_t l = sample.l - detector_[0].lowPass(sample.l, detector_moveability_);
			const int32_t r = sample.r - detector_[1].lowPass(sample.r, detector_moveability_);
			const int32_t s = std::max(std::abs(l), std::abs(r));
			sum += multiply_32x32_rshift32(s, s);
		}

		const auto ns = static_cast<float>(block.size() * 2);
		mean_ = (static_cast<float>(sum) / kOneQ31f) / ns;
		mean_ = (mean_ * ns + last_mean) / (1 + ns);
		const float rms = static_cast<float>(kOneQ31) * std::sqrt(mean_);

		return std::log(std::max(rms, 1.0f));
	}

	CompressorKnobs configured_{};

	float attack_rate_ = (-1000.0f / kSampleRate);
	float release_rate_ = (-1000.0f / kSampleRate);
	float fraction_ = 0.5;
	float makeup_ = 0;
	float threshold_ = 1;
	int32_t detector_moveability_ = kOneQ15;

	float reduction_envelope_ = 0;
	int32_t current_volume_l_ = 0;
	int32_t current_volume_r_ = 0;
	float log_rms_ = 0;
	float mean_ = 0;
	std::array<ReferenceAntialiasedTanh, 2> saturation_{ReferenceAntialiasedTanh{kSaturation},
	                                                    ReferenceAntialiasedTanh{kSaturation}};
	bool seeded_ = false;

	std::array<ReferenceOnePole, 2> detector_{};

	float attack_ms_ = 0;
	float release_ms_ = 0;

	float base_gain_ = 1.35f;

	int32_t threshold_knob_ = 0;
	int32_t dry_ = 0;
	int32_t wet_ = kOneQ31;
	uint8_t gain_reduction_ = 0;
};

static_assert(std::is_trivially_copyable_v<ReferenceRmsFeedbackCompressor>);

/// @brief The firmware compressor (`RmsFeedbackCompressor`) with its two level defects and its gain wrap fixed: the
/// target a rewrite matches bit for bit.
///
/// The block's sum of squares is added in 64 bits, so it never wraps, and each detector output's magnitude is taken
/// unsigned, so INT32_MIN measures 2^31. The channel gains' targets are held within 5.26 and their ramps saturate, so a
/// gain asked past 32 holds at the rail. Wherever no defect fires it renders exactly as the verbatim reference.
class FixedReferenceRmsFeedbackCompressor {
	/// @return @p step (13.18) lifted to 5.26, saturating.
	[[nodiscard]] static int32_t lift_saturating(int32_t step) {
		return static_cast<int32_t>(std::clamp<int64_t>(int64_t{step} * 256, INT32_MIN, INT32_MAX));
	}

public:
	/// @brief A compressor at the default knobs, fully wet, with no gain reduction.
	FixedReferenceRmsFeedbackCompressor() {
		setAttack(configured_.attack.raw());
		setRelease(configured_.release.raw());
		set_threshold(configured_.threshold.raw());
		setRatio(configured_.ratio.raw());
		setSidechain(configured_.sidechain_hpf.raw());
		setBlend(configured_.blend.raw());
	}

	/// @brief Takes @p knobs, recomputing only when they changed.
	void configure(const CompressorKnobs& knobs) {
		if (knobs == configured_) {
			return;
		}
		setAttack(knobs.attack.raw());
		setRelease(knobs.release.raw());
		if (knobs.threshold != configured_.threshold) {
			set_threshold(knobs.threshold.raw());
		}
		setRatio(knobs.ratio.raw());
		setSidechain(knobs.sidechain_hpf.raw());
		setBlend(knobs.blend.raw());
		configured_ = knobs;
	}

	/// @brief The threshold this block renders with, from a knob position (Q31 of the knob's travel).
	void set_threshold(int32_t threshold) {
		threshold_knob_ = threshold;
		threshold_ = 1 - 0.8f * (static_cast<float>(threshold_knob_) / kOneQ31f);
	}

	/// @return The threshold this block renders with, as a knob position (Q31 of the knob's travel).
	[[nodiscard]] int32_t threshold() const { return threshold_knob_; }

	/// @brief Makeup gain in nepers at no reduction.
	void set_base_gain(float base_gain) { base_gain_ = base_gain; }

	/// @brief No gain reduction at the start of the next block, and the saturation seeded again.
	void reset() {
		reduction_envelope_ = 0;
		makeup_ = 0;
		mean_ = 0;
		seeded_ = false;
	}

	/// @brief Compresses @p block in place.
	/// @param volume_l, volume_r The channels' linear gain, 4.27 signed.
	/// @param final_volume The peak-to-peak volume scale, 3.29.
	/// @param scratch Holds the block as it came in, for the blend; read only when the blend is below fully wet.
	void render(std::span<RawFrame> block, int32_t volume_l, int32_t volume_r, int32_t final_volume,
	            CompressorScratch scratch) {
		if (wet_ != kOneQ31) {
			std::ranges::copy(block, scratch.begin());
		}

		if (!seeded_) {
			raw_shaping::antialiased_tanh_seed(kSaturator, saturation_l_, block[0].l);
			raw_shaping::antialiased_tanh_seed(kSaturator, saturation_r_, block[0].r);
			seeded_ = true;
		}
		const float threshold = updateMakeup(static_cast<float>(block.size()), final_volume);

		const float over = std::max<float>(0, (log_rms_ - threshold));

		reduction_envelope_ = runEnvelope(reduction_envelope_, over, static_cast<float>(block.size()));

		const float reduction = -reduction_envelope_ * fraction_;

		const float gain_nepers = base_gain_ + makeup_ + reduction;

		float gain = std::exp(gain_nepers);
		gain = std::min<float>(gain, 31);

		// Fixed: the target gains held within 5.26 (the legacy's wrap past 32) and the steps' lift saturating; the
		// ramp then never leaves 5.26, and its saturating add only says so.
		const float final_volume_l = std::clamp(gain * static_cast<float>(volume_l >> 9), -8388608.f, 8388607.f);
		const float final_volume_r = std::clamp(gain * static_cast<float>(volume_r >> 9), -8388608.f, 8388607.f);

		const int32_t increment_l = lift_saturating(
		    static_cast<int32_t>((final_volume_l - (current_volume_l_ >> 8)) / static_cast<float>(block.size())));
		const int32_t increment_r = lift_saturating(
		    static_cast<int32_t>((final_volume_r - (current_volume_r_ >> 8)) / static_cast<float>(block.size())));

		for (std::size_t i = 0; i < block.size(); i++) {
			RawFrame& sample = block[i];
			current_volume_l_ = add_saturate(current_volume_l_, increment_l);
			current_volume_r_ = add_saturate(current_volume_r_, increment_r);

			sample.l = multiply_32x32_rshift32(sample.l, current_volume_l_) << 4;
			sample.l = raw_shaping::antialiased_tanh(kSaturator, saturation_l_, sample.l);

			sample.r = multiply_32x32_rshift32(sample.r, current_volume_r_) << 4;
			sample.r = raw_shaping::antialiased_tanh(kSaturator, saturation_r_, sample.r);

			if (wet_ != kOneQ31) {
				sample.l = multiply_32x32_rshift32(sample.l, wet_);
				sample.l = multiply_accumulate_32x32_rshift32_rounded(sample.l, scratch[i].l, dry_);
				sample.l <<= 1;
				sample.r = multiply_32x32_rshift32(sample.r, wet_);
				sample.r = multiply_accumulate_32x32_rshift32_rounded(sample.r, scratch[i].r, dry_);
				sample.r <<= 1;
			}
		}

		gain_reduction_ = static_cast<uint8_t>(std::clamp<int32_t>(static_cast<int32_t>(-(reduction) * 4 * 4), 0, 127));
		log_rms_ = measureLevel(block);
	}

	/// @brief render at neutral channel gain, with @p final_volume (3.29) scaled.
	void render_volume_neutral(std::span<RawFrame> block, int32_t final_volume, CompressorScratch scratch) {
		render(block, 1 << 27, 1 << 27, final_volume >> 3, scratch);
	}

	/// @return The last block's gain reduction for the LEDs, 0 to 127.
	[[nodiscard]] uint8_t gain_reduction() const { return gain_reduction_; }

	/// @brief The compressor between blocks, read-only.
	[[nodiscard]] View view() const {
		return {
		    .configured = configured_,
		    .attack_rate = attack_rate_,
		    .release_rate = release_rate_,
		    .fraction = fraction_,
		    .makeup = makeup_,
		    .threshold = threshold_,
		    .detector_moveability = deluge::dsp::Q<31>::from_raw(detector_moveability_),
		    .reduction_envelope = reduction_envelope_,
		    .current_volume_l = deluge::dsp::Q<26>::from_raw(current_volume_l_),
		    .current_volume_r = deluge::dsp::Q<26>::from_raw(current_volume_r_),
		    .log_rms = log_rms_,
		    .mean = mean_,
		    .saturation_drive = kSaturator.drive,
		    .saturation_l = saturation_l_,
		    .saturation_r = saturation_r_,
		    .seeded = seeded_,
		    .detector_l = detector_l_,
		    .detector_r = detector_r_,
		    .attack_ms = attack_ms_,
		    .release_ms = release_ms_,
		    .base_gain = base_gain_,
		    .threshold_knob = deluge::dsp::Q<31>::from_raw(threshold_knob_),
		    .dry = deluge::dsp::Q<31>::from_raw(dry_),
		    .wet = deluge::dsp::Q<31>::from_raw(wet_),
		    .gain_reduction = gain_reduction_,
		};
	}

private:
	using AntialiasedTanh = deluge::dsp::fixed::AntialiasedTanh;
	using OnePole = deluge::dsp::fixed::OnePole;
	using EmptyBlock = deluge::dsp::EmptyBlock;

	static constexpr uint32_t kSaturation = 3;
	static constexpr AntialiasedTanh::Coefficients kSaturator = AntialiasedTanh::coefficients({.drive = kSaturation});

	/// @return |@p x| as an unsigned value: INT32_MIN gives 2^31.
	[[nodiscard]] static uint32_t magnitude(int32_t x) {
		return x < 0 ? 0u - static_cast<uint32_t>(x) : static_cast<uint32_t>(x);
	}

	void setAttack(int32_t attack) {
		attack_ms_ = detail::compressor_attack_ms(attack);
		attack_rate_ = (-1000.0f / kSampleRate) / attack_ms_;
	}

	void setRelease(int32_t release) {
		release_ms_ = detail::compressor_release_ms(release);
		release_rate_ = (-1000.0f / kSampleRate) / release_ms_;
	}

	void setRatio(int32_t ratio) { fraction_ = detail::ratio_fraction(ratio); }

	void setSidechain(int32_t sidechain_hpf) {
		const float fc = detail::compressor_sidechain_hz(sidechain_hpf) / static_cast<float>(kSampleRate);
		const float wc = fc / (1 + fc);
		detector_moveability_ = static_cast<int32_t>(wc * static_cast<float>(kOneQ31));
	}

	void setBlend(int32_t blend) {
		dry_ = kOneQ31 - blend;
		wet_ = blend;
	}

	float updateMakeup(float num_samples, int32_t final_volume) {
		const float song_volume = logf(final_volume + 1e-10);

		const float threshold = song_volume * threshold_;
		const float last = makeup_;
		makeup_ = std::max<float>((song_volume - threshold - 1) * fraction_, 0);
		makeup_ = runEnvelope(last, makeup_, num_samples);
		return threshold;
	}

	[[nodiscard]] float runEnvelope(float current, float desired, float num_samples) const {
		if (desired > current) {
			return desired + std::exp(attack_rate_ * num_samples) * (current - desired);
		}
		return desired + std::exp(release_rate_ * num_samples) * (current - desired);
	}

	float measureLevel(std::span<const RawFrame> block) {
		const float last_mean = mean_;
		const OnePole::Coefficients detector{.m = deluge::dsp::Q<31>::from_raw(detector_moveability_),
		                                     .mode = OnePole::Mode::LOW_PASS};

		int64_t sum = 0;
		for (const RawFrame sample : block) {
			const int32_t l = deluge::dsp::wrapping_sub(
			    sample.l, OnePole::step<OnePole::Mode::LOW_PASS>(detector, EmptyBlock{}, detector_l_,
			                                                     deluge::dsp::Q<31>::from_raw(sample.l))
			                  .raw());
			const int32_t r = deluge::dsp::wrapping_sub(
			    sample.r, OnePole::step<OnePole::Mode::LOW_PASS>(detector, EmptyBlock{}, detector_r_,
			                                                     deluge::dsp::Q<31>::from_raw(sample.r))
			                  .raw());
			const uint32_t s = std::max(magnitude(l), magnitude(r));
			sum += static_cast<int64_t>((static_cast<uint64_t>(s) * s) >> 32);
		}

		const auto ns = static_cast<float>(block.size() * 2);
		mean_ = (static_cast<float>(sum) / kOneQ31f) / ns;
		mean_ = (mean_ * ns + last_mean) / (1 + ns);
		const float rms = static_cast<float>(kOneQ31) * std::sqrt(mean_);

		return std::log(std::max(rms, 1.0f));
	}

	CompressorKnobs configured_{};

	float attack_rate_ = (-1000.0f / kSampleRate);
	float release_rate_ = (-1000.0f / kSampleRate);
	float fraction_ = 0.5;
	float makeup_ = 0;
	float threshold_ = 1;
	int32_t detector_moveability_ = kOneQ15;

	float reduction_envelope_ = 0;
	int32_t current_volume_l_ = 0;
	int32_t current_volume_r_ = 0;
	float log_rms_ = 0;
	float mean_ = 0;
	AntialiasedTanh::State saturation_l_{};
	AntialiasedTanh::State saturation_r_{};
	bool seeded_ = false;

	OnePole::State detector_l_{};
	OnePole::State detector_r_{};

	float attack_ms_ = 0;
	float release_ms_ = 0;

	float base_gain_ = 1.35f;

	int32_t threshold_knob_ = 0;
	int32_t dry_ = 0;
	int32_t wet_ = kOneQ31;
	uint8_t gain_reduction_ = 0;
};

static_assert(std::is_trivially_copyable_v<FixedReferenceRmsFeedbackCompressor>);

/// @brief Folds every value of @p v into @p d, in the legacy compressor's member order, floats by their bits.
inline void digest(const View& v, Digest& d) {
	d.add(v.configured.attack.raw());
	d.add(v.configured.release.raw());
	d.add(v.configured.threshold.raw());
	d.add(v.configured.ratio.raw());
	d.add(v.configured.sidechain_hpf.raw());
	d.add(v.configured.blend.raw());
	d.add(v.attack_rate);
	d.add(v.release_rate);
	d.add(v.fraction);
	d.add(v.makeup);
	d.add(v.threshold);
	d.add(v.detector_moveability.raw());
	d.add(v.reduction_envelope);
	d.add(v.current_volume_l.raw());
	d.add(v.current_volume_r.raw());
	d.add(v.log_rms);
	d.add(v.mean);
	d.add(v.saturation_drive);
	d.add(v.saturation_l.position);
	d.add(v.saturation_drive);
	d.add(v.saturation_r.position);
	d.add(v.seeded);
	d.add(v.detector_l.z.raw());
	d.add(v.detector_r.z.raw());
	d.add(v.attack_ms);
	d.add(v.release_ms);
	d.add(v.base_gain);
	d.add(v.threshold_knob.raw());
	d.add(v.dry.raw());
	d.add(v.wet.raw());
	d.add(v.gain_reduction);
}

/// @return The digest of @p v alone.
[[nodiscard]] inline uint64_t digest(const View& v) {
	Digest d;
	digest(v, d);
	return d.value;
}

} // namespace compressor_reference
