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
#include "dsp/float/dynamics/level_detector.h"
#include "dsp/core/stereo_sample.h"

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <span>

namespace deluge::dsp::fp {

namespace {

/// |x|, one low for a negative x and so defined for INT32_MIN: nothing next to the level this measures.
[[nodiscard]] int32_t magnitude(int32_t x) {
	return x ^ (x >> 31);
}

} // namespace

LevelDetector::LevelDetector(Settings settings)
    : attack_((-1000.0f / kSampleRateHz) / settings.attack_ms),
      release_((-1000.0f / kSampleRateHz) / settings.release_ms) {
}

float LevelDetector::follow(float current, float target, float num_samples) const {
	const float rate = (target > current) ? attack_ : release_;
	return target + (std::exp(rate * num_samples) * (current - target));
}

StereoLevel LevelDetector::measure(std::span<const StereoSample> block) {
	int32_t sum_l = 0;
	int32_t sum_r = 0;
	// The magnitudes 8 bits down, so up to 256 full-scale frames sum without overflowing; the means scale them back.
	for (const StereoSample frame : block) {
		sum_l += magnitude(frame.l.raw()) >> 8;
		sum_r += magnitude(frame.r.raw()) >> 8;
	}
	const auto n = static_cast<float>(block.size());
	return measure_means(256.f * static_cast<float>(sum_l) / n, 256.f * static_cast<float>(sum_r) / n, block.size());
}

StereoLevel LevelDetector::measure_means(float mean_l, float mean_r, size_t num_samples) {
	const auto n = static_cast<float>(num_samples);
	// The smoothing weighs the block by its length against the last level.
	mean_l = ((mean_l * n) + smoothed_l_) / (1 + n);
	mean_r = ((mean_r * n) + smoothed_r_) / (1 + n);
	smoothed_l_ = follow(smoothed_l_, mean_l, n);
	const float level_l = std::log(smoothed_l_ + 1e-24f);
	smoothed_r_ = follow(smoothed_r_, mean_r, n);
	return {.l = level_l, .r = std::log(smoothed_r_ + 1e-24f)};
}

void LevelDetector::reset() {
	smoothed_l_ = 0;
	smoothed_r_ = 0;
}

} // namespace deluge::dsp::fp
