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

module;

#include "plugin/types/engine_drawing.h"
#include "plugin/types/float_param.h"

module deluge.instruments.modern.drawing;

import std.compat;
import deluge.instruments.modern.audio.rows;

namespace deluge::instruments::modern::drawing {

namespace {

/// Harmonics the string's drawing sums: more than its width shows past the first few.
constexpr int kHarmonics = 16;
/// The pitch the drawing rings at: the loop's loss depends on it, and the record carries no note.
constexpr float kReferenceHz = 220.f;
constexpr float kSampleRate = 44100.f;
constexpr float kPi = std::numbers::pi_v<float>;

/// The row's param @p id.
const plugin::FloatParam& param(uint32_t id) {
	const auto params = modern::audio::rows::ResonatorRow::params();
	const auto p = std::ranges::find_if(params, [&](const plugin::FloatParam& q) { return q.id.value == id; });
	return p != params.end() ? *p : params.front();
}

/// The row's @p id from @p values, clamped to its range; NaN and missing as its default.
float value_of(std::span<const float> values, uint32_t id) {
	const plugin::FloatParam& p = param(id);
	const float v = id < values.size() && !std::isnan(values[id]) ? values[id] : p.default_value;
	return std::clamp(v, p.min, p.max);
}

} // namespace

void resonator_string(std::span<const float> values, float seconds_since_strike, float level,
                      std::span<float> displacement) {
	const float position = std::clamp(value_of(values, modern::audio::rows::kResonatorPosition), 0.f, 1.f);
	const float decay = value_of(values, modern::audio::rows::kResonatorDecay);
	const float brightness = std::clamp(value_of(values, modern::audio::rows::kResonatorBrightness), 0.f, 1.f);
	const float t = std::isnan(seconds_since_strike) ? 0.f : std::max(0.f, seconds_since_strike);
	// The loop as the string builds it: a pass's gain falls 60 dB in the decay (at most 0.9999), and its damping FIR
	// (b, 1 − 2b, b) with b = (1 − brightness) / 4 takes |1 − 2b + 2b·cos ω| more from a harmonic at ω a sample
	const float period = kSampleRate / kReferenceHz;
	const float gain =
	    std::clamp(std::exp2(-std::log2(1000.f) * period / std::max(decay * kSampleRate, 1.f)), 0.f, 0.9999f);
	const float b = (1.f - brightness) * 0.25f;
	const float passes = t * kReferenceHz;
	std::array<float, kHarmonics> weight{};
	float norm = 0.f;
	for (int n = 1; n <= kHarmonics; ++n) {
		const auto nf = static_cast<float>(n);
		const float loss = std::abs(1.f - (2.f * b) + (2.f * b * std::cos(2.f * kPi * nf / period)));
		weight[n - 1] = std::sin(nf * kPi * position) / (nf * nf) * std::pow(gain * loss, passes);
		norm += 1.f / (nf * nf);
	}
	const std::size_t count = displacement.size();
	for (std::size_t i = 0; i < count; ++i) {
		const float x = count > 1 ? static_cast<float>(i) / static_cast<float>(count - 1) : 0.f;
		float y = 0.f;
		for (int n = 1; n <= kHarmonics; ++n) {
			y += weight[n - 1] * std::sin(static_cast<float>(n) * kPi * x);
		}
		displacement[i] = std::clamp(level * y / norm, -std::abs(level), std::abs(level));
	}
	if (count > 0) {
		displacement.front() = 0.f; // the bridges hold the ends
		displacement.back() = 0.f;
	}
}

float resonator_decay_point(std::span<const float> values) {
	const plugin::FloatParam& p = param(modern::audio::rows::kResonatorDecay);
	const float d = value_of(values, modern::audio::rows::kResonatorDecay);
	return std::clamp(std::log(d / p.min) / std::log(p.max / p.min), 0.f, 1.f);
}

plugin::DrawingKind resonator_overview() {
	return plugin::DrawingKind::ResonatorString;
}

plugin::DrawingKind resonator_drawing_for(uint32_t param_id) {
	switch (param_id) {
	case modern::audio::rows::kResonatorPosition:
		return plugin::DrawingKind::TurnedModes;
	case modern::audio::rows::kResonatorDecay:
		return plugin::DrawingKind::TurnedDecay;
	default:
		return plugin::DrawingKind::None;
	}
}

} // namespace deluge::instruments::modern::drawing
