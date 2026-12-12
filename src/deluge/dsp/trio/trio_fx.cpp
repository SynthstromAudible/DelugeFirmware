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

#include "dsp/trio/trio_fx.h"
#include "modulation/params/param.h"
#include "util/functions.h"

#include <algorithm>
#include <argon.hpp>
#include <array>
#include <cmath>
#include <cstddef>
#include <numbers>

namespace params = deluge::modulation::params;

namespace {

/// The block is carried through the kernel this many samples at a time (two float buffers of it on the stack). A
/// whole number of the kernel's runs, and each chunk glides its share of the block's knob change, so a long block
/// voices as one render of it would.
constexpr std::size_t kChunk = 2 * deluge::dsp::fp::trio::kRun;
static_assert(kChunk % 4 == 0);

/// Below this (about −120 dBFS) on both channels, with no input, the trio has rung out.
constexpr float kQuiet = 1e-6f;

/// A knob's word (−2^31 … 2^31 − 1) as 0 … 1.
[[nodiscard]] float unit(q31_t knob) {
	return (static_cast<float>(knob) * 0x1p-32f) + 0.5f;
}

/// @p from moved @p t of the way to @p to, knob by knob.
[[nodiscard]] TrioFX::Kernel::Settings between(const TrioFX::Kernel::Settings& from, const TrioFX::Kernel::Settings& to,
                                               float t) {
	return {.pitch = from.pitch + ((to.pitch - from.pitch) * t),
	        .spread = from.spread + ((to.spread - from.spread) * t),
	        .resonance = from.resonance + ((to.resonance - from.resonance) * t),
	        .movement = from.movement + ((to.movement - from.movement) * t)};
}

} // namespace

int32_t TrioFX::tailFor(const Kernel::Settings& settings) {
	namespace trio = deluge::dsp::fp::trio;
	const float lowest = settings.pitch - (settings.spread * trio::kMaxSpreadOctaves)
	                     - (trio::kMaxMovementOctaves * (settings.movement * settings.movement));
	const float hz = 440.f * std::exp2(lowest);
	const float q = trio::kLowestQ * std::exp2(settings.resonance * trio::kResonanceOctaves);
	// A band's ring falls as e^(−π·f·t / Q), so from 10× full scale to kQuiet takes ln(1e7) · Q / (π·f) seconds
	const float seconds = (16.118f / std::numbers::pi_v<float>)*q / hz;
	const float samples = std::min(seconds * 44100.f, static_cast<float>(kMaxTailSamples - kFadeSamples));
	return static_cast<int32_t>(samples) + kFadeSamples;
}

TrioFX::Kernel::Settings TrioFX::settingsFor(int32_t rate, int32_t depth, q31_t offset, q31_t feedback) {
	// Rate is exponential (getExp: a doubling per 2^26, ±8 octaves over the knob); 0.65 of an octave per octave puts
	// the centre band half an octave above 440 Hz at the knob's centre and 16 Hz – 20 kHz at its ends
	const float ratio = static_cast<float>(std::max(rate, int32_t{1}))
	                    / static_cast<float>(paramNeutralValues[params::GLOBAL_MOD_FX_RATE]);
	const float pitch = std::clamp(0.5f + (0.65f * std::log2(ratio)), -5.2f, 5.7f);
	// Depth is a parabola (getFinalParameterValueVolume): neutral at the knob's centre, 4× neutral at its top
	const float depthRatio = static_cast<float>(std::max(depth, int32_t{0}))
	                         / (4.f * static_cast<float>(paramNeutralValues[params::GLOBAL_MOD_FX_DEPTH]));
	const float spread = std::min(std::sqrt(depthRatio), 1.f);
	return {.pitch = pitch, .spread = spread, .resonance = unit(feedback), .movement = unit(offset)};
}

void TrioFX::process(std::span<StereoSample> buffer, int32_t rate, int32_t depth, q31_t offset, q31_t feedback,
                     bool anySoundComingIn) {
	const Kernel::Settings settings = settingsFor(rate, depth, offset, feedback);
	const auto size = static_cast<int32_t>(buffer.size());
	// How far into the tail the block starts, or −1 while input comes in
	int32_t intoTail = -1;
	if (anySoundComingIn) {
		samplesWithoutInput_ = 0;
		asleep_ = false;
		tail_ = tailFor(settings);
	}
	else {
		if (asleep_) {
			return;
		}
		if (samplesWithoutInput_ >= tail_) {
			sleep();
			return;
		}
		intoTail = samplesWithoutInput_;
		samplesWithoutInput_ += size;
	}
	const int32_t fadeFrom = tail_ - kFadeSamples;
	const bool fading = intoTail >= 0 && intoTail + size > fadeFrom;

	const Kernel::Settings from = fresh_ ? settings : last_;
	fresh_ = false;
	last_ = settings;
	float peak = 0.f;
	alignas(16) float left[kChunk];
	alignas(16) float right[kChunk];
	for (std::size_t at = 0; at < buffer.size(); at += kChunk) {
		const std::size_t n = std::min(kChunk, buffer.size() - at);
		StereoSample* samples = buffer.data() + at;
		// q31 to float: the interleaved load splits the frames into left and right, the conversion with 31 fraction
		// bits scales them
		std::size_t i = 0;
		for (; i + 4 <= n; i += 4) {
			const auto [l, r] = Argon<int32_t>::LoadInterleaved<2>(&samples[i].l);
			l.ConvertTo<float, 31>().StoreTo(&left[i]);
			r.ConvertTo<float, 31>().StoreTo(&right[i]);
		}
		for (; i < n; ++i) {
			left[i] = static_cast<float>(samples[i].l) * 0x1p-31f;
			right[i] = static_cast<float>(samples[i].r) * 0x1p-31f;
		}

		const float reached = static_cast<float>(at + n) / static_cast<float>(buffer.size());
		kernel_.render(at + n == buffer.size() ? settings : between(from, settings, reached),
		               std::span<const float>{left, n}, std::span<const float>{right, n}, std::span<float>{left, n},
		               std::span<float>{right, n});

		// The tail's last kFadeSamples ramp to zero, so a tail cut short (kMaxTailSamples) doesn't click; input
		// coming back mid-fade ramps back up at the same rate, rather than jumping to the ring's level
		if (fading || gain_ < 1.f) {
			constexpr float kStep = 1.f / static_cast<float>(kFadeSamples);
			for (i = 0; i < n; ++i) {
				const float wanted =
				    fading ? static_cast<float>(tail_ - (intoTail + static_cast<int32_t>(at + i))) * kStep : 1.f;
				gain_ = std::clamp(wanted, 0.f, gain_ + kStep);
				left[i] *= gain_;
				right[i] *= gain_;
			}
		}

		// Float to q31: the conversion saturates, so a ringing band past full scale clips rather than wraps
		i = 0;
		Argon<float> loudest{0.f};
		for (; i + 4 <= n; i += 4) {
			const Argon<float> l = Argon<float>::Load(&left[i]);
			const Argon<float> r = Argon<float>::Load(&right[i]);
			loudest = loudest.Max(l.Absolute().Max(r.Absolute()));
			argon::store_interleaved<2>(
			    &samples[i].l, std::array<Argon<int32_t>, 2>{l.ConvertTo<int32_t, 31>(), r.ConvertTo<int32_t, 31>()});
		}
		ArgonHalf<float> pair = loudest.GetLow().Max(loudest.GetHigh());
		peak = std::max(peak, std::max<float>(pair.GetLane<0>(), pair.GetLane<1>()));
		for (; i < n; ++i) {
			peak = std::max(peak, std::max(std::abs(left[i]), std::abs(right[i])));
			samples[i].l = static_cast<q31_t>(std::clamp(left[i] * 0x1p31f, -0x1p31f, 0x1.fffffep30f));
			samples[i].r = static_cast<q31_t>(std::clamp(right[i] * 0x1p31f, -0x1p31f, 0x1.fffffep30f));
		}
	}

	if (!anySoundComingIn && peak < kQuiet) {
		sleep();
	}
}

void TrioFX::sleep() {
	kernel_.silence();
	asleep_ = true;
	gain_ = 1.f; // the filters are silent, so whatever wakes them starts at full level
}
