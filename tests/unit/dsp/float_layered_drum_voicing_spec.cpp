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

// The layered-drum voicing: closed-form curves from its knobs to the resonator kernels' physical settings. Its curve
// is dB-linear over about 70 dB and exactly 0 and 1 at its ends; the period spans 24…2400 samples at 48 kHz
// and scales with the rate; the string's comb delay follows BODY and TUNE; the tube's poles stay inside the unit
// circle; every setting is finite across the knobs' range.

#include "dsp/core/mono.h"
#include "dsp/core/sample.h"
#include "dsp/float/envelope/envelope.h"
#include "dsp/float/filter/chamberlin_svf.h"
#include "dsp/float/physical/layered_drum_voicing.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <numbers>
#include <span>
#include <vector>

#include "support/matchers/value_matchers.h" // IWYU pragma: keep — host: use of undeclared identifier 'to_be_at_least'
#include "support/spec_main.h"
#include <cppspec.hpp>

using namespace deluge::dsp;
namespace vv = deluge::dsp::fp::voicing;

#pragma clang fp contract(off) reassociate(off) reciprocal(off)

namespace {

/// Whether every float of @p v is finite.
[[nodiscard]] bool finite(const vv::LayeredDrumResonatorVoicing& v) {
	const f32 all[] = {v.comb.delay,
	                   v.comb.feedback,
	                   v.comb.glide_samples,
	                   v.comb.line_length,
	                   v.comb_input_gain,
	                   v.loop_feed_gain,
	                   v.string.frequency,
	                   v.string.loop_gain,
	                   v.string.tap_gain,
	                   v.string.period_glide_samples,
	                   v.string.gain_glide_samples,
	                   v.string.line_length,
	                   v.tube.period,
	                   v.tube.reflection,
	                   v.tube.drive_pole,
	                   v.tube.junction_pole,
	                   v.tube.far_pole,
	                   v.tube.far_gain,
	                   v.tube.glide_samples,
	                   v.tube.line_length,
	                   v.diffuse,
	                   v.direct};
	for (const f32 x : all) {
		if (!std::isfinite(x)) {
			return false;
		}
	}
	return true;
}

/// The TUNE knob for byte @p b.
[[nodiscard]] f32 tune(int b) {
	return static_cast<f32>(b) / 255.f;
}

} // namespace

// clang-format off
// NOLINTNEXTLINE(cert-err58-cpp,cppcoreguidelines-avoid-non-const-global-variables)
describe float_layered_drum_voicing_spec_body("the layered-drum resonator voicing", ${
	it("layered_drum_curve is monotone, 0 at 0, 1 at 1, ≈ 70 dB span", _ {
		expect(vv::layered_drum_curve(0.f)).to_equal(0.f);
		expect(vv::layered_drum_curve(1.f)).to_equal(1.f);
		expect(vv::layered_drum_curve(-3.f)).to_equal(0.f);
		expect(vv::layered_drum_curve(7.f)).to_equal(1.f);
		f32 last = 0.f;
		bool rising = true;
		for (int i = 1; i <= 4096; ++i) {
			const f32 y = vv::layered_drum_curve(static_cast<f32>(i) / 4096.f);
			rising = rising && y > last;
			last = y;
		}
		expect(rising).to_be_true();
		// dB-linear above its foot (x of a half and up): about 70 dB per unit of x.
		for (const f32 x : {0.5f, 0.7f, 0.9f}) {
			const double slope = 20.0 * std::log10(vv::layered_drum_curve(x + 0.1f) / vv::layered_drum_curve(x)) / 0.1;
			expect(std::fabs(slope - 70.0)).to_be_less_than(3.0);
		}
	});
	it("D spans 24…2400 at 48 kHz and scales with fs", _ {
		for (const f32 fs : {48000.f, 96000.f, 44100.f}) {
			const f32 scale = fs / 48000.f;
			const auto top = vv::layered_drum_tube_voicing(0.5f, 0.5f, tune(255), fs);
			const auto bottom = vv::layered_drum_tube_voicing(0.5f, 0.5f, tune(24), fs);
			expect(std::fabs(top.tube.period - (24.f * scale))).to_be_less_than(1e-3f * scale);
			expect(std::fabs(bottom.tube.period - (2400.f * scale))).to_be_less_than(1e-2f * scale);
			const auto s = vv::layered_drum_string_voicing(0.5f, 0.5f, tune(24), fs);
			expect(std::fabs((1.f / s.string.frequency) - (2400.f * scale))).to_be_less_than(0.05f * scale);
			// Below TUNE 24 (kept for tempo sync) it holds the longest period.
			expect(vv::layered_drum_tube_voicing(0.5f, 0.5f, tune(3), fs).tube.period).to_equal(bottom.tube.period);
			// Lines long enough for the longest period.
			to_be_at_least(expect(s.string.line_length), (2400.f * scale) + 4.f);
			to_be_at_least(expect(bottom.tube.line_length), (1200.f * scale) + 4.f);
			to_be_at_least(expect(s.comb.line_length), (192.f * scale) + 4.f);
		}
	});
	it("the comb delay depends on BODY and TUNE", _ {
		const auto a = vv::layered_drum_string_voicing(0.5f, 0.7f, tune(60), 48000.f);
		const auto b = vv::layered_drum_string_voicing(0.5f, 0.7f, tune(200), 48000.f);
		const auto c = vv::layered_drum_string_voicing(0.5f, 0.2f, tune(200), 48000.f);
		expect(a.comb.delay).not_().to_equal(b.comb.delay);
		expect(b.comb.delay).not_().to_equal(c.comb.delay);
		// (0.2 + 0.8·clamp(B − t/2, 0, 1))·192, t = 1 − (TUNE − 24)/231.
		const double t = 1.0 - ((200.0 - 24.0) / 231.0);
		const double expected = (0.2 + (0.8 * std::clamp((0.7 * 255.0 / 255.0) - (t / 2.0), 0.0, 1.0))) * 192.0;
		expect(std::fabs(b.comb.delay - expected)).to_be_less_than(1e-3);
		expect(std::fabs(b.comb.feedback - (0.4 + (0.45 * 0.7)))).to_be_less_than(1e-6);
		expect(std::fabs(b.string.tap_gain + (0.25 + (0.5 * 0.7)))).to_be_less_than(1e-6);
	});
	it("tube poles are inside the unit circle for every BODY", _ {
		for (const f32 fs : {24000.f, 44100.f, 48000.f, 96000.f, 192000.f}) {
			for (int byte = 0; byte <= 255; ++byte) {
				const auto v = vv::layered_drum_tube_voicing(0.5f, static_cast<f32>(byte) / 255.f, 0.5f, fs);
				for (const f32 pole : {v.tube.drive_pole, v.tube.junction_pole, v.tube.far_pole}) {
					to_be_at_least(expect(pole), 0.f);
					expect(pole).to_be_less_than(1.f);
				}
				// The far end inverts and reflects less than it receives.
				const f32 p = v.tube.far_pole;
				const f32 dc = v.tube.far_gain / ((1.f - p) * (1.f - p));
				expect(dc).to_be_less_than(0.f);
				expect(dc).to_be_greater_than(-1.f);
			}
		}
		// At 48 kHz: the driven end's 0.767, the junction's and far end's from BODY.
		const auto v = vv::layered_drum_tube_voicing(0.5f, 128.f / 255.f, 0.5f, 48000.f);
		expect(std::fabs(v.tube.drive_pole - 0.767327f)).to_be_less_than(1e-6f);
		expect(std::fabs(v.diffuse - (0.5f + (0.412537575f * 128.f / 255.f)))).to_be_less_than(1e-6f);
	});
	it("settings are finite across a 64³ knob grid", _ {
		bool ok = true;
		for (const f32 fs : {44100.f, 48000.f}) {
			for (int d = 0; d < 64; ++d) {
				for (int b = 0; b < 64; ++b) {
					for (int t = 0; t < 64; ++t) {
						const f32 decay = static_cast<f32>(d) / 63.f;
						const f32 body = static_cast<f32>(b) / 63.f;
						const f32 tn = static_cast<f32>(t) / 63.f;
						ok = ok && finite(vv::layered_drum_string_voicing(decay, body, tn, fs))
						     && finite(vv::layered_drum_tube_voicing(decay, body, tn, fs));
					}
				}
			}
		}
		expect(ok).to_be_true();
	});

	context("the layer", _ {
		/// @p n samples of an envelope from @p settings, gated at its first sample.
		const auto envelope = [](const fp::Envelope::Settings& settings, std::size_t n) {
			Mono<fp::Envelope> env{settings};
			env.on<&fp::Envelope::gate_on>();
			std::vector<f32> out(n);
			for (f32& y : out) {
				y = env.render();
			}
			return out;
		};
		it("pitch runs 20 Hz to 4.5 kHz, rising", _ {
			expect(vv::layered_drum_pitch_hz(0.f)).to_equal(20.f);
			expect(vv::layered_drum_pitch_hz(1.f)).to_equal(4500.f);
			for (int i = 1; i <= 255; ++i) {
				expect(vv::layered_drum_pitch_hz(static_cast<f32>(i) / 255.f)).to_be_greater_than(vv::layered_drum_pitch_hz(static_cast<f32>(i - 1) / 255.f));
			}
		});
		it("depth scales with fs", _ {
			// The same deviation in Hz at 24 and 48 kHz: A³·12000 Hz.
			for (const f32 a : {-1.27f, -0.6f, 0.f, 0.4f, 1.f, 1.27f}) {
				const f32 at24 = vv::layered_drum_depth(a, 24000.f) * 24000.f;
				const f32 at48 = vv::layered_drum_depth(a, 48000.f) * 48000.f;
				expect(std::fabs(at24 - at48)).to_be_less_than(1e-2f);
				expect(std::fabs(at24 - (a * a * a * 12000.f))).to_be_less_than(1e-2f);
			}
		});
		it("the sweep lands on exactly 0 and holds", _ {
			for (const f32 rate : {0.f, 0.3f, 0.7f, 1.f}) {
				const f32 fs = 24000.f;
				const auto y = envelope(vv::layered_drum_sweep(rate, fs), 200000);
				const std::size_t zero = static_cast<std::size_t>(std::ranges::find(y, 0.f) - y.begin());
				expect(zero).to_be_less_than(y.size());
				expect(std::ranges::all_of(std::span{y}.subspan(zero), [](f32 v) { return v == 0.f; })).to_be_true();
				// Its length: 2^31/(c(rate)·67086496 + 22369) ticks at 24 kHz, 4 s at rate 0 and 1.3 ms at 1.
				const double ticks = 2147483648.0 / ((vv::layered_drum_curve(rate) * 67086496.0) + 22369.0);
				expect(std::fabs(static_cast<double>(zero) - ticks)).to_be_less_than(std::max(0.02 * ticks, 1.5));
				// From 1, its first sample one tick down the curve: c(1 − 1/T).
				expect(std::fabs(y[0] - vv::layered_drum_curve(static_cast<f32>(1.0 - (1.0 / ticks))))).to_be_less_than(2e-3f);
			}
			// The smoothing's pole: 0.4346 at 24 kHz.
			const double g = std::tan(std::numbers::pi * vv::layered_drum_sweep_smoothing(24000.f));
			expect(std::fabs(((1.0 - g) / (1.0 + g)) - 0.4346)).to_be_less_than(1e-3);
		});
		it("the modulator rates span their range", _ {
			expect(std::fabs(vv::layered_drum_mod_sine_hz(0.f) - 0.025f)).to_be_less_than(1e-3f);
			expect(std::fabs(vv::layered_drum_mod_sine_hz(1.f) - 1500.f)).to_be_less_than(1.f);
			expect(std::fabs((vv::layered_drum_random_rate(0.5f, 48000.f) * 48000.f) - vv::layered_drum_mod_sine_hz(0.5f))).to_be_less_than(1e-2f);
		});
		it("the amp EG's attack runs 0.33 ms to 1 s and its release 1.3 ms to 4 s, longer with velocity", _ {
			const f32 fs = 24000.f;
			// A release's time to fall 60 dB from its peak, and the share of the release that takes: c(y) = 1e-3 at
			// y = 1 + ln(1e-3·(1 − e⁻⁸) + e⁻⁸)/8. (The landing on exactly 0 is the curve's last, rounding-sensitive dB.)
			const double share = -std::log((1e-3 * (1.0 - std::exp(-8.0))) + std::exp(-8.0)) / 8.0;
			const auto peak_at = [&](const fp::Envelope::Settings& s) {
				const auto y = envelope(s, 400000);
				return static_cast<f32>(std::ranges::find(y, 1.f) - y.begin());
			};
			const auto fall_60 = [&](const fp::Envelope::Settings& s) {
				const auto y = envelope(s, 400000);
				const auto top = static_cast<std::size_t>(std::ranges::find(y, 1.f) - y.begin());
				const auto below = std::find_if(y.begin() + static_cast<std::ptrdiff_t>(top), y.end(), [](f32 v) { return v < 1e-3f; });
				return static_cast<double>(below - y.begin()) - static_cast<double>(top);
			};
			expect(std::fabs(peak_at(vv::layered_drum_amp_eg(vv::LayeredDrumEg::AD, 0.f, 1.f, 0.f, fs)) - 8.f)).to_be_less_than(2.f);
			// The 1 s attack timed to 0.999, the same share of it (1 − c(1 − x) = 0.999 where c(1 − x) = 1e-3).
			const auto slow = envelope(vv::layered_drum_amp_eg(vv::LayeredDrumEg::AD, 1.f, 1.f, 0.f, fs), 48000);
			const auto rise = static_cast<double>(std::ranges::find_if(slow, [](f32 v) { return v >= 0.999f; }) - slow.begin());
			expect(std::fabs((rise / share / 24000.0) - 1.0)).to_be_less_than(0.01);
			const double short_release = fall_60(vv::layered_drum_amp_eg(vv::LayeredDrumEg::AD, 0.f, 0.f, 0.f, fs)) / share;
			const double long_release = fall_60(vv::layered_drum_amp_eg(vv::LayeredDrumEg::AD, 0.f, 1.f, 0.f, fs)) / share;
			expect(std::fabs(short_release - 32.0)).to_be_less_than(2.0);
			expect(std::fabs((long_release / 96000.0) - 1.0)).to_be_less_than(0.01);
			const double loud = fall_60(vv::layered_drum_amp_eg(vv::LayeredDrumEg::AD, 0.f, 1.f, 1.f, fs)) / share;
			expect(std::fabs((loud / long_release) - (1.0 / (1.0 - (31.0 / 64.0))))).to_be_less_than(0.01);
			// AD rises fast and concave, EXP slowly: at a quarter of the attack AD is past a half, EXP below a tenth.
			const auto ad = envelope(vv::layered_drum_amp_eg(vv::LayeredDrumEg::AD, 1.f, 1.f, 0.f, fs), 24000);
			const auto ex = envelope(vv::layered_drum_amp_eg(vv::LayeredDrumEg::EXP, 1.f, 1.f, 0.f, fs), 24000);
			expect(ad[6000]).to_be_greater_than(0.5f);
			expect(ex[6000]).to_be_less_than(0.1f);
			to_be_at_least(expect(ex[0]), 0.f);
			expect(ex[0]).to_be_less_than(0.01f);
		});
		it("the multi-peak attack has three bursts", _ {
			const auto y = envelope(vv::layered_drum_amp_eg(vv::LayeredDrumEg::MULTI_PEAK, 1.f, 0.5f, 0.f, 24000.f), 60000);
			int bursts = y[0] > 0.8f ? 1 : 0; // from rest straight to about 0.86
			for (std::size_t i = 1; i < y.size(); ++i) {
				bursts += (y[i] - y[i - 1]) > 0.3f ? 1 : 0;
			}
			expect(bursts).to_equal(3);
			expect(std::fabs(y[0] - 0.86f)).to_be_less_than(0.02f);
			const f32 lowest = *std::min_element(y.begin(), y.begin() + 20000);
			expect(std::fabs(lowest - 0.45f)).to_be_less_than(0.02f);
			// The amp's smoothing pole: 0.94925 at 24 kHz.
			const double g = std::tan(std::numbers::pi * vv::layered_drum_amp_smoothing(24000.f));
			expect(std::fabs(((1.0 - g) / (1.0 + g)) - 0.94925)).to_be_less_than(1e-4);
		});
		it("the noise filters take their gains and the 20 Hz to 4.8 kHz sweep", _ {
			const auto hp = vv::layered_drum_noise_filter(2, 24000.f);
			const auto lp = vv::layered_drum_noise_filter(3, 24000.f);
			const auto bp = vv::layered_drum_noise_filter(4, 24000.f);
			expect(hp.mode).to_equal(fp::ChamberlinSvf::Mode::HIGH);
			expect(lp.mode).to_equal(fp::ChamberlinSvf::Mode::LOW);
			expect(bp.mode).to_equal(fp::ChamberlinSvf::Mode::BAND);
			expect(std::fabs(lp.gain_at_0 - 0.487f) + std::fabs(lp.gain_at_1 - 0.414f)).to_be_less_than(1e-6f);
			expect(std::fabs(hp.gain_at_0 - 0.473f) + std::fabs(hp.gain_at_1 - 0.265f)).to_be_less_than(1e-6f);
			expect(std::fabs(bp.gain_at_0 - 0.490f) + std::fabs(bp.gain_at_1 - 0.343f)).to_be_less_than(1e-6f);
			expect(std::fabs(lp.coefficient_scale - 1.17033f)).to_be_less_than(1e-4f);
			expect(std::fabs(lp.coefficient_floor - 0.005236f)).to_be_less_than(1e-5f);
			// At 48 kHz the same corners: f = 2·sin(π·fc/fs) at 20 Hz and 4.8 kHz.
			const auto at48 = vv::layered_drum_noise_filter(3, 48000.f);
			const double top = 2.0 * std::sin(std::numbers::pi * 4800.0 / 48000.0);
			const double bottom = 2.0 * std::sin(std::numbers::pi * 20.0 / 48000.0);
			expect(std::fabs((at48.coefficient_scale + at48.coefficient_floor) - top)).to_be_less_than(2e-4);
			expect(std::fabs(at48.coefficient_floor - bottom)).to_be_less_than(2e-5);
		});
		it("bit levels are whole numbers from 2^24 − 1 down to 1, 6 at the middle", _ {
			expect(vv::layered_drum_bit_levels(0.f)).to_equal(16777215.f);
			expect(vv::layered_drum_bit_levels(0.5f)).to_equal(6.f);
			expect(vv::layered_drum_bit_levels(1.f)).to_equal(1.f);
			expect(vv::layered_drum_bit_levels(220.f / 255.f)).to_equal(1.f);
			for (int i = 1; i <= 255; ++i) {
				const f32 n = vv::layered_drum_bit_levels(static_cast<f32>(i) / 255.f);
				expect(n).to_equal(std::floor(n));
				to_be_at_least(expect(n), 1.f);
				to_be_at_most(expect(n), vv::layered_drum_bit_levels(static_cast<f32>(i - 1) / 255.f));
			}
		});
		it("fold, drive and level map to their stages", _ {
			expect(vv::layered_drum_fold(1.f)).to_equal(0.5f);
			expect(vv::layered_drum_fold(0.f)).to_equal(0.f);
			expect(vv::layered_drum_drive(0.37f)).to_equal(0.37f);
			// LEVEL byte/520.4, times 1 + 0.05·velocity byte.
			expect(std::fabs(vv::layered_drum_level(1.f, 0.f) - (255.f / 520.4f))).to_be_less_than(1e-3f);
			expect(std::fabs(vv::layered_drum_level(1.f, 1.f) - ((255.f / 520.4f) * (1.f + (0.05f * 31.f))))).to_be_less_than(1e-3f);
		});
	});
});
// clang-format on

DELUGE_SPEC(float_layered_drum_voicing_spec, float_layered_drum_voicing_spec_body)
