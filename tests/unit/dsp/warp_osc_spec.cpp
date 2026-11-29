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

// fp::warp::Osc: the unwarped saw's harmonics, exact identities (harmonic ×2 = double pitch; syncs repeat at the
// master's period; a noise sync resets on its crossing), slot order, bounded feedback, the 2x path's fundamental, and
// every lane of a pack equal to the scalar stage in every mode.

#include "dsp/core/flush_to_zero.h"
#include "dsp/core/pack_f32.h"
#include "dsp/float/filter/halfband.h"
#include "dsp/float/osc/saw_bands.h"
#include "dsp/float/osc/tri_bands.h"
#include "dsp/float/osc/u32_pack.h"
#include "dsp/float/warp/warp_osc.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cppspec.hpp>
#include <cstddef>
#include <cstdint>
#include <numbers>
#include <span>
#include <vector>

#include "warp_spec_support.h"

#include "support/spec_main.h"

using namespace deluge::dsp;
using namespace deluge::dsp::fp;

// The spec's own float arithmetic rounds as written, as the stage's does, so its twin built with the device's float
// flags (warp_osc_unsafe_math_spec) holds the stage to the same results.
#pragma clang fp contract(off) reassociate(off) reciprocal(off)

namespace {

struct Setup {
	warp::Shape shape = warp::Shape::SAW;
	warp::Rate rate = warp::Rate::X1;
	std::array<warp::Mode, 2> modes{warp::Mode::OFF, warp::Mode::OFF};
	bool feedback = false; ///< Slot 0 is FM_PHASE with feedback.
	warp::OscSettings osc{};
	std::array<warp::SlotSettings, 2> slots{};
};

/// The scalar stage's output for @p s over @p n render-rate samples, both slots reading @p signal and @p master.
[[nodiscard]] std::vector<f32> render(const Setup& s, std::size_t n, std::span<const f32> signal = {},
                                      std::span<const uint32_t> master = {}) {
	warp::Osc<f32> osc;
	osc.set_shape(s.shape);
	osc.set_rate(s.rate);
	osc.set_slot(0, s.modes[0], s.feedback);
	osc.set_slot(1, s.modes[1]);
	osc.configure(0, s.osc, s.slots);
	osc.reset();
	std::vector<f32> out(n);
	std::vector<uint32_t> phase(n);
	warp::Inputs<f32> in;
	in.signal = {signal, signal};
	in.master = {master, master};
	osc.render(out, phase, in);
	return out;
}

/// A sine at @p freq cycles per sample, @p n samples.
[[nodiscard]] std::vector<f32> sine(double freq, std::size_t n) {
	std::vector<f32> x(n);
	for (std::size_t i = 0; i < n; ++i) {
		x[i] = static_cast<f32>(std::sin(2.0 * std::numbers::pi * freq * static_cast<double>(i)));
	}
	return x;
}

constexpr std::array kAllModes{warp::Mode::FM_LINEAR,  warp::Mode::FM_PHASE, warp::Mode::SYNC_HARD,
                               warp::Mode::SYNC_RATIO, warp::Mode::RING,     warp::Mode::AM,
                               warp::Mode::PW_SQUEEZE, warp::Mode::PW_ASYM,  warp::Mode::PW_HARMONIC,
                               warp::Mode::FOLD,       warp::Mode::DRIVE};

} // namespace

// clang-format off
describe warp_osc_spec_body("warped oscillator", ${
	fp::FlushToZero ftz;
	build_saw_bands();
	build_tri_bands();
	it("renders the band-limited saw's harmonics with no slots", _ {
		const std::vector<f32> y = render({.osc = {.frequency = 0.04f}}, 1600);
		for (int k = 1; k <= 5; ++k) {
			const double expected = 2.0 / (std::numbers::pi * k);
			expect(warp_spec::bin(y, 0.04 * k)).to_be_within(0.02 * expected).of(expected);
		}
	});
	it("doubles the pitch exactly with a harmonic ratio of 2", _ {
		const std::vector<f32> warped = render({.modes = {warp::Mode::PW_HARMONIC, warp::Mode::OFF},
		                                        .osc = {.frequency = 1.f / 64.f}, .slots = {{{.depth = 0.125f}, {}}}},
		                                       512);
		const std::vector<f32> doubled = render({.osc = {.frequency = 2.f / 64.f}}, 512);
		for (std::size_t i = 0; i < 512; ++i) { expect(warped[i]).to_equal(doubled[i]); }
	});
	it("repeats at the base pitch under a ratio sync", _ {
		const std::vector<f32> y = render({.modes = {warp::Mode::SYNC_RATIO, warp::Mode::OFF},
		                                   .osc = {.frequency = 1.f / 128.f}, .slots = {{{.ratio = 2.5f}, {}}}},
		                                  512);
		for (std::size_t i = 128; i < 384; ++i) { expect(y[i + 128]).to_equal(y[i]); }
		// An unwarped saw at this pitch repeats too: the sync must also have changed the wave.
		const std::vector<f32> plain = render({.osc = {.frequency = 1.f / 128.f}}, 512);
		double largest = 0.0;
		for (std::size_t i = 0; i < 512; ++i) {
			largest = std::max(largest, std::abs(static_cast<double>(y[i] - plain[i])));
		}
		expect(largest).to_be_greater_than(0.5);
	});
	it("repeats at the master's pitch under a hard sync", _ {
		std::vector<uint32_t> master(512);
		for (std::size_t i = 0; i < 512; ++i) { master[i] = static_cast<uint32_t>(i + 1) * (uint32_t{1} << 25); }
		const std::vector<f32> y =
		    render({.modes = {warp::Mode::SYNC_HARD, warp::Mode::OFF}, .osc = {.frequency = 0.0123f}}, 512, {}, master);
		for (std::size_t i = 128; i < 384; ++i) { expect(y[i + 128]).to_equal(y[i]); }
	});
	it("resets on a noise modulator's rising crossing", _ {
		std::vector<f32> signal(64, -1.f);
		std::fill(signal.begin() + 40, signal.end(), 1.f);
		const std::vector<f32> y =
		    render({.modes = {warp::Mode::SYNC_HARD, warp::Mode::OFF}, .osc = {.frequency = 0.0123f}}, 64, signal);
		expect(y[40]).to_equal(0.f); // the saw read at phase 0
		expect(y[39]).not_().to_equal(0.f);
	});
	it("depends on slot order", _ {
		const warp::OscSettings osc{.frequency = 0.01f};
		const std::vector<f32> a = render({.modes = {warp::Mode::PW_SQUEEZE, warp::Mode::PW_HARMONIC}, .osc = osc,
		                                   .slots = {{{.depth = 0.5f}, {.depth = 0.3f}}}},
		                                  400);
		const std::vector<f32> b = render({.modes = {warp::Mode::PW_HARMONIC, warp::Mode::PW_SQUEEZE}, .osc = osc,
		                                   .slots = {{{.depth = 0.3f}, {.depth = 0.5f}}}},
		                                  400);
		double largest = 0.0;
		for (std::size_t i = 0; i < 400; ++i) {
			largest = std::max(largest, std::abs(static_cast<double>(a[i] - b[i])));
		}
		expect(largest).to_be_greater_than(1e-2);
	});
	it("keeps full-depth feedback finite and bounded for a second", _ {
		const std::vector<f32> y = render({.modes = {warp::Mode::FM_PHASE, warp::Mode::OFF}, .feedback = true,
		                                   .osc = {.frequency = 0.005f}, .slots = {{{.depth = 1.f}, {}}}},
		                                  44100);
		for (f32 v : y) {
			expect(std::isfinite(v)).to_be_true();
			expect(std::abs(v)).to_be_less_than(1.2f);
		}
	});
	it("keeps the fundamental through the 2x path and its decimator", _ {
		const std::vector<f32> y2 = render({.rate = warp::Rate::X2, .osc = {.frequency = 0.04f}}, 2 * (1600 + 64));
		HalfbandDecimator<f32> d;
		std::vector<f32> y(y2.size() / 2);
		d.decimate(y2, y);
		const std::vector<f32> window(y.begin() + 64, y.end());
		const double expected = 2.0 / std::numbers::pi;
		expect(warp_spec::bin(window, 0.04)).to_be_within(0.01 * expected).of(expected);
	});
	it("runs every lane as the scalar stage, bit for bit, in every mode", _ {
		constexpr std::size_t kN = 256;
		for (warp::Mode mode : kAllModes) {
			for (bool feedback : {false, true}) {
				if (feedback && mode != warp::Mode::FM_PHASE) { continue; }
				warp::Osc<Pack<f32, 4>> packed;
				packed.set_shape(warp::Shape::PULSE);
				packed.set_rate(warp::Rate::X2);
				packed.set_slot(0, mode, feedback);
				packed.set_slot(1, warp::Mode::PW_ASYM);
				std::array<std::vector<f32>, 4> signal;
				std::array<std::vector<uint32_t>, 4> master;
				std::vector<Pack<f32, 4>> signal_packed(kN);
				std::vector<U32Pack<4>> master_packed(kN);
				std::array<Setup, 4> setups;
				for (std::size_t l = 0; l < 4; ++l) {
					const auto lane = static_cast<f32>(l + 1);
					setups[l] = {.shape = warp::Shape::PULSE, .rate = warp::Rate::X2,
					             .modes = {mode, warp::Mode::PW_ASYM}, .feedback = feedback,
					             .osc = {.frequency = 0.01f * lane, .pulse_width = 0.3f},
					             .slots = {{{.depth = 0.2f * lane, .ratio = 0.5f + lane}, {.depth = 0.5f}}}};
					packed.configure(l, setups[l].osc, setups[l].slots);
					signal[l] = sine(0.003 * static_cast<double>(l + 1), kN);
					master[l].resize(kN);
					for (std::size_t i = 0; i < kN; ++i) {
						master[l][i] = static_cast<uint32_t>(i + 1) * increment_of(0.007f * lane);
						signal_packed[i].set(l, signal[l][i]);
						master_packed[i].set(l, master[l][i]);
					}
				}
				packed.reset();
				std::vector<Pack<f32, 4>> out(kN);
				std::vector<U32Pack<4>> phase(kN);
				warp::Inputs<Pack<f32, 4>> in;
				const bool sync_from_master = mode == warp::Mode::SYNC_HARD;
				const std::span<const Pack<f32, 4>> packed_signal{signal_packed};
				in.signal = {packed_signal, packed_signal};
				if (sync_from_master) { in.master = {std::span<const U32Pack<4>>{master_packed}, {}}; }
				packed.render(out, phase, in);
				for (std::size_t l = 0; l < 4; ++l) {
					const std::vector<f32> scalar = sync_from_master ? render(setups[l], kN, signal[l], master[l])
					                                                 : render(setups[l], kN, signal[l]);
					for (std::size_t i = 0; i < kN; ++i) { expect(out[i].get(l)).to_equal(scalar[i]); }
				}
			}
		}
	});
});
// clang-format on
DELUGE_SPEC(warp_osc_spec, warp_osc_spec_body)
