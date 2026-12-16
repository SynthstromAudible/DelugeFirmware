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
/// @brief The filter kernels as a workload family (filter_workloads.h): each kernel in its wrapper, behind the
/// interface the references have, so a @ref filter_workloads::FilterRun plays it block by block and
/// @ref filter_workloads::first_parting compares it with the reference.
///
/// A family is mono or stereo, as the workloads it plays: a kernel's mono and stereo forms are different wrappers
/// (`Mono<Svf>` or `Stereo<Svf>`, `Mono<FadeInMono>` or `Mono<FadeIn>`), so each adapter is built for one form and
/// aborts if handed the other. Each digest folds the same values in the same order as its reference's, so a kernel's
/// state digest equals the reference's exactly when the two states agree. The set is the reference here;
/// filters_reference_spec plays the firmware's against it.

#pragma once

#include "dsp/core/buffer_view.h"
#include "dsp/core/mono.h"
#include "dsp/core/stereo.h"
#include "dsp/core/types.h"
#include "dsp/fixed/filter/fade_in.h"
#include "dsp/fixed/filter/filter_modes.h"
#include "dsp/fixed/filter/high_pass_ladder.h"
#include "dsp/fixed/filter/low_pass_ladder.h"
#include "dsp/fixed/filter/one_pole.h"
#include "dsp/fixed/filter/svf.h"
#include "dsp/fixed/noise/cong.h"
#include "filter_workloads.h"
#include "reference_filters.h"
#include "util/synth_noise.h"

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <optional>
#include <span>
#include <type_traits>

namespace kernel_filters {

using filter_workloads::Digest;

/// @brief The fade in its wrapper for one form: `Mono<FadeIn>` over stereo frames, `Mono<FadeInMono>` over samples.
template <bool kStereo>
using FadeWrapper = std::conditional_t<kStereo, deluge::dsp::Mono<deluge::dsp::fixed::FadeIn>,
                                       deluge::dsp::Mono<deluge::dsp::fixed::FadeInMono>>;

/// @brief Blends @p block (wet) with the dry copy in @p scratch through @p fade, in the block's form.
template <bool kStereo>
void blend(FadeWrapper<kStereo>& fade, std::span<int32_t> block, std::span<int32_t> scratch) {
	const std::span<int32_t> dry = scratch.first(block.size());
	if constexpr (kStereo) {
		const auto frames = deluge::dsp::as_frames(deluge::dsp::typed_view(block));
		fade.render_block(deluge::dsp::as_frames(deluge::dsp::typed_view(dry)), frames, frames);
	}
	else {
		fade.render_block(deluge::dsp::typed_view(dry), deluge::dsp::typed_view(block), deluge::dsp::typed_view(block));
	}
}

/// @brief Folds a fade's dry and wet levels into @p d, as @ref filters_reference::ReferenceDryWetFade::digest does.
inline void digest_fade(const deluge::dsp::fixed::FadeIn::State& s, Digest& d) {
	d.add(s.dry);
	d.add(s.wet.raw());
}

/// @brief Folds an SVF's integrators (left, then right), its coefficients and its fade into @p d, as
/// @ref filters_reference::ReferenceStateVariableFilter::digest does: equal once `configure` has run.
inline void digest_svf(const deluge::dsp::fixed::Svf::State& left, const deluge::dsp::fixed::Svf::State& right,
                       const deluge::dsp::fixed::Svf::Coefficients& c, const deluge::dsp::fixed::FadeIn::State& fade,
                       Digest& d) {
	for (const deluge::dsp::fixed::Svf::State& channel : {left, right}) {
		d.add(channel.low.raw());
		d.add(channel.band.raw());
	}
	d.add(c.fc.raw());
	d.add(c.q.raw());
	d.add(c.in.raw());
	d.add(c.c_low.raw());
	d.add(c.c_band.raw());
	d.add(c.c_high.raw());
	d.add(c.mode == deluge::dsp::fixed::Svf::Mode::BAND);
	digest_fade(fade, d);
}

/// @brief The low-pass ladder kernel the app runs.
using AppLowPassLadder = deluge::dsp::fixed::LowPassLadder<>;

/// @brief What the reference low-pass ladder's digest folds beyond the kernel's state and coefficients: the mode last
/// configured, and two values its configure writes only in some modes, the third feedback (left from the last 24dB
/// or drive block while in 12dB) and the oversampling flag (left from the last drive block). The kernel reads neither
/// outside the modes that set them, so a test holds them as the reference does.
struct LadderHeld {
	deluge::dsp::fixed::LowPassLadderMode mode{}; ///< The mode last configured.
	int32_t feedback = 0;                         ///< The third feedback as last written, Q30.
	bool oversample = false;                      ///< The oversampling flag as last written.

	/// @brief Takes a configure in mode @p m that produced @p c: what the reference's configure writes.
	void take(deluge::dsp::fixed::LowPassLadderMode m, const AppLowPassLadder::Coefficients& c) {
		mode = m;
		if (m != deluge::dsp::fixed::LowPassLadderMode::TRANSISTOR_12DB) {
			feedback = c.feedbacks[2].raw();
		}
		if (m == deluge::dsp::fixed::LowPassLadderMode::TRANSISTOR_24DB_DRIVE) {
			oversample = AppLowPassLadder::ladder_of(c.mode) == AppLowPassLadder::Ladder::DRIVE_OVERSAMPLED;
		}
	}
};

/// @brief Folds a low-pass ladder's mode, followers and sections (left, then right), coefficients, held values and
/// fade into @p d, as @ref filters_reference::ReferenceLowPassLadder::digest does.
inline void digest_low_pass_ladder(const LadderHeld& held, const AppLowPassLadder::State& left,
                                   const AppLowPassLadder::State& right, const AppLowPassLadder::Coefficients& c,
                                   const deluge::dsp::fixed::FadeIn::State& fade, Digest& d) {
	d.add(held.mode);
	for (const AppLowPassLadder::State& channel : {left, right}) {
		d.add(channel.noise.y.raw());
		for (const deluge::dsp::fixed::OnePole::State& section : channel.sections) {
			d.add(section.z.raw());
		}
	}
	d.add(c.processed_resonance.raw());
	d.add(c.divide_by_total_moveability_and_processed_resonance.raw());
	d.add(c.moveability.raw());
	d.add(c.morph.raw());
	d.add(c.divide_by_one_plus_tanned.raw());
	d.add(c.feedbacks[0].raw());
	d.add(c.feedbacks[1].raw());
	d.add(held.feedback);
	d.add(held.oversample);
	digest_fade(fade, d);
}

/// @brief Folds a high-pass ladder's sections and saturator position (left, then right), coefficients and fade into
/// @p d, as @ref filters_reference::ReferenceHighPassLadder::digest does.
inline void digest_high_pass_ladder(const deluge::dsp::fixed::HighPassLadder::State& left,
                                    const deluge::dsp::fixed::HighPassLadder::State& right,
                                    const deluge::dsp::fixed::HighPassLadder::Coefficients& c,
                                    const deluge::dsp::fixed::FadeIn::State& fade, Digest& d) {
	for (const deluge::dsp::fixed::HighPassLadder::State& channel : {left, right}) {
		d.add(channel.high_pass_1.z.raw());
		d.add(channel.low_pass_1.z.raw());
		d.add(channel.high_pass_3.z.raw());
		d.add(channel.saturator.position);
	}
	d.add(c.moveability.raw());
	d.add(c.morph.raw());
	d.add(c.processed_resonance.raw());
	d.add(c.divide_by_processed_resonance.raw());
	d.add(c.low_pass_1_feedback.raw());
	d.add(c.high_pass_3_feedback.raw());
	d.add(c.divide_by_total_moveability.raw());
	digest_fade(fade, d);
}

/// @brief The fade alone, as @ref filters_reference::ReferenceDryWetFade.
template <bool kStereo>
class KernelFade {
	using FadeIn = deluge::dsp::fixed::FadeIn;

public:
	void begin() { fade_.template on<&FadeIn::begin>(); }
	void zero() { fade_.template on<&FadeIn::zero>(); }
	[[nodiscard]] bool active() const { return FadeIn::active(fade_.state()); }
	void keepDry(std::span<const int32_t> block, std::span<int32_t> scratch) const {
		std::ranges::copy(block, scratch.begin());
	}
	void blend(std::span<int32_t> block, std::span<int32_t> scratch) {
		kernel_filters::blend<kStereo>(fade_, block, scratch);
	}
	void digest(Digest& d) const { digest_fade(fade_.state(), d); }

private:
	FadeWrapper<kStereo> fade_{};
};

/// @brief `Stereo<Svf>` or `Mono<Svf>` with its fade, as @ref filters_reference::ReferenceStateVariableFilter.
template <bool kStereo>
class KernelSvf {
	using Svf = deluge::dsp::fixed::Svf;
	using FadeIn = deluge::dsp::fixed::FadeIn;
	using Filter = std::conditional_t<kStereo, deluge::dsp::Stereo<Svf>, deluge::dsp::Mono<Svf>>;

public:
	[[nodiscard]] int32_t configure(int32_t gain, const filters_reference::FilterConfig& config,
	                                deluge::dsp::fixed::SvfMode mode) {
		filter_.configure({.gain = gain, .config = filters_reference::typed(config), .mode = mode});
		return Svf::gain(filter_.coefficients());
	}

	void render_mono(std::span<int32_t> block, std::span<int32_t> scratch) {
		if constexpr (kStereo) {
			std::abort();
		}
		render(block, scratch);
	}

	void render_stereo(std::span<int32_t> interleaved, std::span<int32_t> scratch) {
		if constexpr (!kStereo) {
			std::abort();
		}
		render(interleaved, scratch);
	}

	void reset(bool fade) {
		filter_.reset();
		if (fade) {
			fade_.template on<&FadeIn::begin>();
		}
	}

	void zero() {
		filter_.reset();
		fade_.template on<&FadeIn::zero>();
	}

	/// @brief Folds the integrators (left, then right: zero in mono), the coefficients, and the fade into @p d.
	/// @details Equal to the reference's digest once `configure` has run: before it the kernel's default mode is BAND
	/// where the reference's band flag is false, and `zero()` resets only the integrators where the reference's resets
	/// its coefficients too. Every workload configures before each block.
	void digest(Digest& d) const {
		Svf::State left{};
		Svf::State right{};
		if constexpr (kStereo) {
			left = filter_.left();
			right = filter_.right();
		}
		else {
			left = filter_.state();
		}
		digest_svf(left, right, filter_.coefficients(), fade_.state(), d);
	}

private:
	void render(std::span<int32_t> block, std::span<int32_t> scratch) {
		const bool fading = FadeIn::active(fade_.state());
		if (fading) {
			std::ranges::copy(block, scratch.begin());
		}
		if constexpr (kStereo) {
			const auto frames = deluge::dsp::as_frames(deluge::dsp::typed_view(block));
			filter_.render_block(frames, frames);
		}
		else {
			filter_.render_block(deluge::dsp::typed_view(block), deluge::dsp::typed_view(block));
		}
		if (fading) {
			blend<kStereo>(fade_, block, scratch);
		}
	}

	Filter filter_{};
	FadeWrapper<kStereo> fade_{};
};

/// @brief `Stereo<LowPassLadder<>>` or `Mono<…>` with its fade, drawing on the synth's noise stream, as
/// @ref filters_reference::ReferenceLowPassLadder.
/// @details The reference keeps two values its configure writes only in some modes: the third feedback (left over from
/// the last 24dB or drive block while in 12dB) and the oversampling flag (left over from the last drive block). Its
/// digest folds both, so the adapter holds them as the reference does; the kernel itself reads neither outside the
/// modes that set them.
template <bool kStereo>
class KernelLowPassLadder {
	using Ladder = deluge::dsp::fixed::LowPassLadder<>;
	using FadeIn = deluge::dsp::fixed::FadeIn;
	using Filter = std::conditional_t<kStereo, deluge::dsp::Stereo<Ladder>, deluge::dsp::Mono<Ladder>>;
	using LowPassLadderMode = deluge::dsp::fixed::LowPassLadderMode;

public:
	[[nodiscard]] int32_t configure(int32_t gain, const filters_reference::FilterConfig& config,
	                                LowPassLadderMode mode) {
		filter_.configure({.gain = gain, .config = filters_reference::typed(config), .mode = mode});
		const Ladder::Coefficients& c = filter_.coefficients();
		held_.take(mode, c);
		return Ladder::gain(c);
	}

	void render_mono(std::span<int32_t> block, std::span<int32_t> scratch) {
		if constexpr (kStereo) {
			std::abort();
		}
		render(block, scratch);
	}

	void render_stereo(std::span<int32_t> interleaved, std::span<int32_t> scratch) {
		if constexpr (!kStereo) {
			std::abort();
		}
		render(interleaved, scratch);
	}

	/// @brief The sections silenced, the noise follower kept (the kernel's reset), and with @p fade the fade begun.
	void reset(bool fade) {
		filter_.reset();
		if (fade) {
			fade_.template on<&FadeIn::begin>();
		}
	}

	/// @brief Every member zero, as the reference's zeroing reset: the noise follower and the coefficients too.
	void zero() {
		filter_ = Filter{};
		held_ = {};
		fade_.template on<&FadeIn::zero>();
	}

	/// @brief Folds the mode, each channel's follower and sections (left, then right: zero in mono), the
	/// coefficients, the held values, and the fade into @p d, in the reference's order.
	void digest(Digest& d) const {
		Ladder::State left{};
		Ladder::State right{};
		if constexpr (kStereo) {
			left = filter_.left();
			right = filter_.right();
		}
		else {
			left = filter_.state();
		}
		digest_low_pass_ladder(held_, left, right, filter_.coefficients(), fade_.state(), d);
	}

private:
	void render(std::span<int32_t> block, std::span<int32_t> scratch) {
		const bool fading = FadeIn::active(fade_.state());
		if (fading) {
			std::ranges::copy(block, scratch.begin());
		}
		if constexpr (kStereo) {
			const auto frames = deluge::dsp::as_frames(deluge::dsp::typed_view(block));
			filter_.render_block(frames, frames, deluge::synth_noise);
		}
		else {
			filter_.render_block(deluge::dsp::typed_view(block), deluge::dsp::typed_view(block), deluge::synth_noise);
		}
		if (fading) {
			blend<kStereo>(fade_, block, scratch);
		}
	}

	Filter filter_{};
	FadeWrapper<kStereo> fade_{};
	LadderHeld held_{};
};

/// @brief `Stereo<HighPassLadder>` or `Mono<…>` with its fade, as @ref
/// filters_reference::ReferenceHighPassLadder.
template <bool kStereo>
class KernelHighPassLadder {
	using Ladder = deluge::dsp::fixed::HighPassLadder;
	using FadeIn = deluge::dsp::fixed::FadeIn;
	using Filter = std::conditional_t<kStereo, deluge::dsp::Stereo<Ladder>, deluge::dsp::Mono<Ladder>>;

public:
	[[nodiscard]] int32_t configure(int32_t gain, const filters_reference::FilterConfig& config) {
		filter_.configure({.gain = gain, .config = filters_reference::typed(config)});
		return Ladder::gain(filter_.coefficients());
	}

	void render_mono(std::span<int32_t> block, std::span<int32_t> scratch) {
		if constexpr (kStereo) {
			std::abort();
		}
		render(block, scratch);
	}

	void render_stereo(std::span<int32_t> interleaved, std::span<int32_t> scratch) {
		if constexpr (!kStereo) {
			std::abort();
		}
		render(interleaved, scratch);
	}

	/// @brief The sections silenced, the saturator's position kept (the kernel's reset), and with @p fade the fade
	/// begun.
	void reset(bool fade) {
		filter_.reset();
		if (fade) {
			fade_.template on<&FadeIn::begin>();
		}
	}

	/// @brief Every member zero, as the reference's zeroing reset: the saturator's position and the coefficients too.
	void zero() {
		filter_ = Filter{};
		fade_.template on<&FadeIn::zero>();
	}

	/// @brief Folds each channel's sections and saturator position (left, then right: zero in mono), the
	/// coefficients, and the fade into @p d, in the reference's order.
	void digest(Digest& d) const {
		Ladder::State left{};
		Ladder::State right{};
		if constexpr (kStereo) {
			left = filter_.left();
			right = filter_.right();
		}
		else {
			left = filter_.state();
		}
		digest_high_pass_ladder(left, right, filter_.coefficients(), fade_.state(), d);
	}

private:
	void render(std::span<int32_t> block, std::span<int32_t> scratch) {
		const bool fading = FadeIn::active(fade_.state());
		if (fading) {
			std::ranges::copy(block, scratch.begin());
		}
		if constexpr (kStereo) {
			const auto frames = deluge::dsp::as_frames(deluge::dsp::typed_view(block));
			filter_.render_block(frames, frames);
		}
		else {
			filter_.render_block(deluge::dsp::typed_view(block), deluge::dsp::typed_view(block));
		}
		if (fading) {
			blend<kStereo>(fade_, block, scratch);
		}
	}

	Filter filter_{};
	FadeWrapper<kStereo> fade_{};
};

/// @brief The kernels as a workload family, in one form: the SVF, both ladders and the fade as kernels, the rest the
/// references.
template <bool kStereo>
struct KernelFamily {
	using LowPassLadder = KernelLowPassLadder<kStereo>;
	using HighPassLadder = KernelHighPassLadder<kStereo>;
	using StateVariableFilter = KernelSvf<kStereo>;
	using DryWetFade = KernelFade<kStereo>;
	using FilterSet = filters_reference::ReferenceFilterSet;

	[[nodiscard]] static filters_reference::FilterScratch filter_scratch(std::span<int32_t> fade,
	                                                                     std::span<int32_t> parallel) {
		return {.fade = fade, .parallel = parallel};
	}

	template <typename T>
	static void digest(const T& object, Digest& d) {
		object.digest(d);
	}
};

/// @return Where @p workload, played through the reference and through the kernels in the workload's form, first
/// parts.
[[nodiscard]] inline std::optional<filter_workloads::Parting>
first_parting(const filter_workloads::FilterWorkload& workload) {
	using filter_workloads::ReferenceFamily;
	return workload.stereo ? filter_workloads::first_parting<ReferenceFamily, KernelFamily<true>>(workload)
	                       : filter_workloads::first_parting<ReferenceFamily, KernelFamily<false>>(workload);
}

/// @return @p workload's record, rendered by the kernels in the workload's form.
[[nodiscard]] inline filter_workloads::WorkloadRecord record(const filter_workloads::FilterWorkload& workload) {
	return workload.stereo ? filter_workloads::record<KernelFamily<true>>(workload)
	                       : filter_workloads::record<KernelFamily<false>>(workload);
}

} // namespace kernel_filters
