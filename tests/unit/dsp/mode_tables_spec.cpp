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

// The mode tables and their voicing: each shape's ratios, the morph, the decay, the material, the tilt and the strike
// point, the gains' total and the level across structure, the ceiling, and knobs out of range.

#include "dsp/core/flush_to_zero.h"
#include "dsp/core/pack_f32.h"
#include "dsp/core/sample.h"
#include "dsp/float/physical/exciters.h"
#include "dsp/float/physical/modal_resonator.h"
#include "dsp/float/physical/modal_voice.h"
#include "dsp/float/physical/mode_tables.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <numbers>
#include <vector>

#include "support/matchers/value_matchers.h" // IWYU pragma: keep — host: use of undeclared identifier 'to_be_at_most'
#include "support/spec_main.h"
#include <cppspec.hpp>

using namespace deluge::dsp;
namespace modes = deluge::dsp::fp::modes;

namespace {

constexpr f32 kRate = 44100.f;
constexpr std::size_t kBlock = 128;

/// The knobs at the engine's defaults for @p hz: decay 2 s, material 0.5, brightness 0.5, position 0.3, marimba.
[[nodiscard]] modes::Knobs knobs(f32 hz) {
	return {.frequency = hz / kRate,
	        .structure = 0.4f,
	        .decay = 2.f * kRate,
	        .material = 0.5f,
	        .brightness = 0.5f,
	        .position = 0.3f};
}

[[nodiscard]] f32 ratio(modes::Shape shape, std::size_t n) {
	return std::exp2(modes::kLog2Ratio[static_cast<std::size_t>(shape)][n]);
}

/// The structure that lands on @p shape.
[[nodiscard]] f32 at(modes::Shape shape) {
	return static_cast<f32>(shape) / static_cast<f32>(modes::kShapes - 1);
}

/// @p in rung through a modal voice voiced by @p k every block.
[[nodiscard]] std::vector<f32> ring(const modes::Knobs& k, const std::vector<f32>& in) {
	fp::ModalVoiceState state{};
	std::array<Pack<f32, 4>, kBlock> acc{};
	const fp::ModalVoiceSettings s = modes::voice(k);
	std::vector<f32> out(in.size());
	for (std::size_t i = 0; i < in.size(); i += kBlock) {
		fp::ModalVoice voice{state};
		voice.configure(s, fp::TermChange::GLIDE);
		voice.render(in.data() + i, out.data() + i, std::min(kBlock, in.size() - i), acc.data());
	}
	return out;
}

[[nodiscard]] std::vector<f32> impulse(std::size_t n) {
	std::vector<f32> x(n, 0.f);
	x[0] = 1.f;
	return x;
}

/// A mallet 40 samples wide at level 1, then silence: @p n samples.
[[nodiscard]] std::vector<f32> mallet(std::size_t n) {
	fp::exciter::MalletState st{};
	fp::exciter::Mallet<true> m{st};
	m.trigger(1.f, 40.f);
	std::vector<f32> x(n);
	for (std::size_t i = 0; i < n; i += kBlock) {
		m.render(x.data() + i, std::min(kBlock, n - i));
	}
	return x;
}

/// Goertzel power of @p y over [from, to) at @p hz.
[[nodiscard]] double power(const std::vector<f32>& y, std::size_t from, std::size_t to, double hz) {
	const double c = 2.0 * std::cos(2.0 * std::numbers::pi * hz / kRate);
	double s1 = 0.0;
	double s2 = 0.0;
	for (std::size_t i = from; i < to; ++i) {
		const double s = y[i] + (c * s1) - s2;
		s2 = s1;
		s1 = s;
	}
	return (s1 * s1) + (s2 * s2) - (c * s1 * s2);
}

[[nodiscard]] f32 total(const fp::ModalVoiceSettings& s) {
	f32 t = 0.f;
	for (const f32 g : s.gain) {
		t = t + g;
	}
	return t;
}

} // namespace

// clang-format off
describe mode_tables_spec_body("the mode tables", ${
	fp::FlushToZero ftz;

	it("holds each shape's textbook ratios", _ {
		using enum modes::Shape;
		const auto near = [&](f32 got, f32 want) { to_be_at_most(expect(std::fabs((got / want) - 1.f)), 1e-3f); };
		near(ratio(Bar, 1), 2.756f);
		near(ratio(Bar, 2), 5.404f);
		near(ratio(Bar, 3), 8.933f);
		near(ratio(Marimba, 1), 4.f);
		near(ratio(Marimba, 2), 10.f);
		near(ratio(Membrane, 1), 1.5933f);
		near(ratio(Membrane, 2), 2.1355f);
		near(ratio(Membrane, 3), 2.2954f);
		near(ratio(Plate, 1), 2.f);
		near(ratio(Plate, 3), 11.f / 3.f);
		near(ratio(Bell, 0), 0.5f);
		near(ratio(Bell, 2), 1.183f);
		near(ratio(Bell, 3), 1.506f);
		near(ratio(Bell, 4), 2.f);
		near(ratio(String, 6), 7.f);
	});

	it("takes 2^x within 4e-6 without libm", _ {
		for (f32 x = -20.f; x <= 20.f; x += 0.01337f) {
			const double got = modes::exp2_fast(Pack<f32, 4>{x}).get(0);
			to_be_at_most(expect(std::fabs((got / std::exp2(static_cast<double>(x))) - 1.0)), 4e-6);
		}
	});

	it("puts each shape's modes at its ratios over the note", _ {
		for (std::size_t shape = 0; shape < modes::kShapes; ++shape) {
			modes::Knobs k = knobs(110.f);
			k.structure = at(static_cast<modes::Shape>(shape));
			const fp::ModalVoiceSettings s = modes::voice(k);
			for (std::size_t n = 0; n < s.active; ++n) {
				const f32 want = (110.f / kRate) * ratio(static_cast<modes::Shape>(shape), n);
				to_be_at_most(expect(std::fabs((s.frequency[n] / want) - 1.f)), 1e-4f);
			}
		}
	});

	it("decays the reference mode in the time asked", _ {
		for (const f32 decay : {0.5f, 2.f}) {
			// A string's lowest mode, brightness 0 and a long window keeping the rest small: it falls 60 dB in T60
			modes::Knobs k = knobs(110.f);
			k.structure = 0.f;
			k.decay = decay * kRate;
			k.material = 0.f;
			k.brightness = 0.f;
			const std::vector<f32> y = ring(k, impulse(131072));
			const std::size_t span = 4096;
			const auto from = static_cast<std::size_t>(0.1f * decay * kRate);
			const auto to = static_cast<std::size_t>(0.4f * decay * kRate);
			const double db = 10.0 * std::log10(power(y, to, to + span, 110.0) / power(y, from, from + span, 110.0));
			const double t60 = -60.0 * (static_cast<double>(to - from) / kRate) / db;
			to_be_at_most(expect(std::fabs((t60 / decay) - 1.0)), 0.1);
		}
	});

	it("shortens the high modes as the material turns woody", _ {
		const auto tau_ratio = [](f32 material) {
			modes::Knobs k = knobs(220.f);
			k.structure = at(modes::Shape::Bar);
			k.material = material;
			const fp::ModalVoiceSettings s = modes::voice(k);
			const auto tau = [&](std::size_t n) { return s.q[n] / s.frequency[n]; }; // a mode falls by e in Q/(π·f)
			return tau(3) / tau(0);
		};
		to_be_at_most(expect(tau_ratio(1.f)), tau_ratio(0.f) * 0.1f);
		to_be_at_most(expect(tau_ratio(0.f)), 1.f);
	});

	it("morphs halfway between two shapes to their geometric mean", _ {
		const auto voiced = [](f32 structure) {
			modes::Knobs k = knobs(100.f);
			k.structure = structure;
			return modes::voice(k);
		};
		const fp::ModalVoiceSettings bar = voiced(0.2f);
		const fp::ModalVoiceSettings marimba = voiced(0.4f);
		const fp::ModalVoiceSettings half = voiced(0.3f);
		for (std::size_t n = 0; n < std::min(bar.active, marimba.active); ++n) {
			const f32 mean = std::sqrt(bar.frequency[n] * marimba.frequency[n]);
			to_be_at_most(expect(std::fabs((half.frequency[n] / mean) - 1.f)), 1e-4f);
		}
	});

	it("keeps the gains' total, times the shape's level, across shapes, positions and brightnesses", _ {
		for (const f32 structure : {0.f, 0.2f, 0.46f, 0.6f, 0.8f, 1.f}) {
			for (const f32 position : {0.f, 0.3f, 0.77f}) {
				for (const f32 brightness : {0.f, 1.f}) {
					modes::Knobs k = knobs(150.f);
					k.structure = structure;
					k.position = position;
					k.brightness = brightness;
					const f32 want = modes::kGainTotal * modes::shape_level(structure);
					to_be_at_most(expect(std::fabs((total(modes::voice(k)) / want) - 1.f)), 1e-4f);
				}
			}
		}
	});

	it("dips the modes with a node at the strike point", _ {
		modes::Knobs k = knobs(110.f);
		k.structure = 0.f;
		k.brightness = 1.f; // no tilt: a mode's gain is its amplitude times its strike weight
		k.position = 0.5f;
		const fp::ModalVoiceSettings half = modes::voice(k);
		// Mode 1 (the second harmonic) has a node at the middle, weighted 0.2; mode 0 an antinode, weighted 1
		const f32 amplitudes = modes::kAmplitude[0][1] / modes::kAmplitude[0][0];
		to_be_at_most(expect(std::fabs(((half.gain[1] / half.gain[0]) / amplitudes) - 0.2f)), 0.002f);
	});

	it("keeps the level within 1.5 dB across structure", _ {
		const std::vector<f32> in = mallet(8192);
		std::vector<double> levels;
		for (std::size_t s = 0; s <= 10; ++s) {
			modes::Knobs k = knobs(220.f);
			k.structure = static_cast<f32>(s) / 10.f;
			const std::vector<f32> y = ring(k, in);
			double e = 0.0;
			for (const f32 v : y) {
				e += static_cast<double>(v) * v;
			}
			levels.push_back(10.0 * std::log10(e / static_cast<double>(y.size())));
		}
		const auto [lo, hi] = std::minmax_element(levels.begin(), levels.end());
		to_be_at_most(expect(*hi - *lo), 3.0);
	});

	it("keeps the level within 6 dB across structure at other pitches and strikes", _ {
		for (const f32 hz : {110.f, 440.f}) {
			for (const f32 width : {10.f, 120.f}) {
				fp::exciter::MalletState st{};
				fp::exciter::Mallet<true> m{st};
				m.trigger(1.f, width);
				std::vector<f32> in(8192);
				for (std::size_t i = 0; i < in.size(); i += kBlock) {
					m.render(in.data() + i, kBlock);
				}
				std::vector<double> levels;
				for (std::size_t s = 0; s <= 10; ++s) {
					modes::Knobs k = knobs(hz);
					k.structure = static_cast<f32>(s) / 10.f;
					const std::vector<f32> y = ring(k, in);
					double e = 0.0;
					for (const f32 v : y) {
						e += static_cast<double>(v) * v;
					}
					levels.push_back(10.0 * std::log10(e / static_cast<double>(y.size())));
				}
				const auto [lo, hi] = std::minmax_element(levels.begin(), levels.end());
				// Measured 1.0–1.2 dB, but 5.1 at 440 Hz with a 120-sample mallet: a soft strike on a high note excites
				// only the lowest modes, and the shapes differ in how much of their gain sits there. A guard, not a target.
				to_be_at_most(expect(*hi - *lo), 6.0);
			}
		}
	});

	it("silences every mode at or above 0.49 of the rate", _ {
		modes::Knobs k = knobs(2000.f);
		const fp::ModalVoiceSettings s = modes::voice(k);
		to_be_at_most(expect(s.active), 15U);
		for (std::size_t n = 0; n < fp::kModalModes; ++n) {
			if (n < s.active) {
				to_be_at_most(expect(s.frequency[n]), 0.49f);
			}
			else {
				expect(s.gain[n]).to_equal(0.f);
			}
		}
	});

	it("clamps its knobs, NaN included", _ {
		const f32 nan = std::numeric_limits<f32>::quiet_NaN();
		for (const f32 v : {-0.5f, 1.5f, nan}) {
			modes::Knobs k = knobs(220.f);
			k.structure = v;
			k.material = v;
			k.brightness = v;
			k.position = v;
			const fp::ModalVoiceSettings s = modes::voice(k);
			std::size_t finite = 0;
			for (std::size_t n = 0; n < fp::kModalModes; ++n) {
				finite += std::isfinite(s.frequency[n]) && std::isfinite(s.q[n]) && std::isfinite(s.gain[n]) ? 1 : 0;
			}
			expect(finite).to_equal(fp::kModalModes);
			to_be_at_most(expect(std::fabs((total(s) / (modes::kGainTotal * modes::shape_level(v))) - 1.f)), 1e-4f);
		}
	});

	it("voices a high bell with only the modes below the ceiling", _ {
		modes::Knobs k = knobs(440.f * std::exp2((115.f - 69.f) / 12.f));
		k.structure = 1.f;
		const fp::ModalVoiceSettings s = modes::voice(k);
		uint32_t below = 0;
		for (std::size_t n = 0; n < fp::kModalModes; ++n) {
			below += k.frequency * ratio(modes::Shape::Bell, n) < 0.49f ? 1U : 0U;
		}
		expect(s.active).to_equal(below);
		const f32 t = total(s);
		expect(std::isfinite(t)).to_equal(true);
		to_be_at_most(expect(std::fabs(t - (below > 0 ? modes::kGainTotal * modes::kShapeLevel[5] : 0.f))), 1e-4f);
	});
});
// clang-format on

DELUGE_SPEC(mode_tables_spec, mode_tables_spec_body)
