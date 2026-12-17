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

// fp::Decay and fp::GrainEnvelope, MI's block-rate envelopes as control kernels: the decay reaches e^-1 when MI's
// does and honours its trigger's sample offset; the grain envelope draws two values per grain start, fires grains at
// MI's density, and reproduces its stream from a seed; NaN settings clamp; digests pin both.

#include "dsp/core/control.h"
#include "dsp/core/kernel.h"
#include "dsp/core/sample.h"
#include "dsp/float/envelope/decay.h"
#include "dsp/float/envelope/grain_envelope.h"

#include "float_kernel_records.h"
#include "reference_mi_macro.h"

#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <vector>

#include "macro_spec_helpers.h"
#include "support/matchers/value_matchers.h" // IWYU pragma: keep — host: use of undeclared identifier 'to_be_at_most'
#include "support/spec_main.h"
#include <cppspec.hpp>

using namespace deluge::dsp;
namespace ref = deluge::dsp::test::mi_macro_ref;
namespace macro = deluge::dsp::test::macro;
using Grain = fp::GrainEnvelope;

#pragma clang fp contract(off) reassociate(off) reciprocal(off)

namespace {

/// One xorshift (13, 17, 5) step and its uniform draw in [0, 1), as fp::GrainEnvelope draws.
struct Xorshift {
	uint32_t x;
	f32 operator()() {
		x ^= x << 13U;
		x ^= x >> 17U;
		x ^= x << 5U;
		return static_cast<f32>(x >> 8U) * 0x1p-24F;
	}
};

/// The grains @p blocks advances of @p n samples start (each a change of the envelope's `from`).
[[nodiscard]] std::size_t grains(Control<Grain>& grain, std::size_t blocks, std::size_t n) {
	std::size_t count = 0;
	f32 from = grain.state().from;
	for (std::size_t b = 0; b < blocks; ++b) {
		static_cast<void>(grain.advance(n));
		count += std::bit_cast<uint32_t>(grain.state().from) != std::bit_cast<uint32_t>(from) ? 1 : 0;
		from = grain.state().from;
	}
	return count;
}

} // namespace

// clang-format off
// NOLINTNEXTLINE(cert-err58-cpp,cppcoreguidelines-avoid-non-const-global-variables)
describe float_control_envelopes_spec_body("fp::Decay and fp::GrainEnvelope", ${
	it("are control kernels", _ {
		expect(control_kernel<fp::Decay>).to_be_true();
		expect(control_kernel<Grain>).to_be_true();
	});

	it("Decay reaches e^-1 when MI does", _ {
		for (const f32 mi_decay : {0.001f, 0.01f, 0.1f}) {
			ref::DecayEnvelope reference{};
			reference.Init();
			reference.Trigger();
			std::size_t theirs = 0;
			while (reference.value() > std::exp(-1.f)) {
				reference.Process(mi_decay);
				theirs += 12;
			}
			// MI's rate per 12-sample block, taken to one sample.
			const auto rate = static_cast<f32>(1.0 - std::pow(1.0 - static_cast<double>(mi_decay), 1.0 / 12.0));
			Control<fp::Decay> decay{{.rate = rate}};
			decay.on<&fp::Decay::trigger>(0U);
			std::size_t ours = 0;
			while (decay.advance(12) > std::exp(-1.f)) {
				ours += 12;
			}
			ours += 12;
			to_be_at_most(expect(std::fabs(static_cast<double>(ours) - static_cast<double>(theirs))), 0.02 * static_cast<double>(theirs) + 12.0);
		}
	});

	it("a trigger's offset shortens the first block's decay", _ {
		constexpr f32 kRate = 0.01f;
		Control<fp::Decay> decay{{.rate = kRate}};
		decay.on<&fp::Decay::trigger>(100U);
		const f32 after = decay.advance(128);
		to_be_at_most(expect(std::fabs(after - std::pow(1.f - kRate, 28.f))), 1e-6f);
		// Past the block, it carries over.
		Control<fp::Decay> later{{.rate = kRate}};
		later.on<&fp::Decay::trigger>(200U);
		expect(later.advance(128)).to_equal(0.f);
		to_be_at_most(expect(std::fabs(later.advance(128) - std::pow(1.f - kRate, 56.f))), 1e-6f);
	});

	it("of two triggers in a block, the earlier one lands", _ {
		constexpr f32 kRate = 0.01f;
		Control<fp::Decay> decay{{.rate = kRate}};
		decay.on<&fp::Decay::trigger>(5U);
		decay.on<&fp::Decay::trigger>(100U);
		to_be_at_most(expect(std::fabs(decay.advance(128) - std::pow(1.f - kRate, 123.f))), 1e-6f);
		Control<Grain> grain{{.rate = 0.01f, .burst_mode = true, .size_ratio = 2.f, .seed = 3}};
		grain.on<&Grain::start_burst>(3U);
		grain.on<&Grain::start_burst>(500U);
		static_cast<void>(grain.advance(128));
		expect(grain.state().pending).to_equal(int64_t{-1});
	});

	it("GrainEnvelope draws exactly two values per grain start", _ {
		Control<Grain> grain{{.rate = 0.01f, .burst_mode = false, .size_ratio = 0.5f, .seed = 7}};
		static_cast<void>(grain.advance(128)); // seeds and starts the first grain
		for (int b = 0; b < 2000; ++b) {
			const Grain::State before = grain.state();
			static_cast<void>(grain.advance(128));
			const Grain::State after = grain.state();
			Xorshift twice{before.rng};
			static_cast<void>(twice());
			static_cast<void>(twice());
			const bool started = std::bit_cast<uint32_t>(after.from) != std::bit_cast<uint32_t>(before.from);
			expect(after.rng).to_equal(started ? twice.x : before.rng);
		}
		Control<Grain> burst{{.rate = 0.01f, .burst_mode = true, .size_ratio = 2.f, .seed = 7}};
		static_cast<void>(burst.advance(128));
		const Grain::State before = burst.state();
		burst.on<&Grain::start_burst>(3U);
		static_cast<void>(burst.advance(128));
		Xorshift twice{before.rng};
		static_cast<void>(twice());
		static_cast<void>(twice());
		expect(burst.state().rng).to_equal(twice.x);
	});

#ifndef DSP_SPEC_ON_QEMU
	it("grain density matches MI", _ {
		for (const f32 density : {0.002f, 0.01f, 0.05f}) {
			// MI's density is per 12-sample block; ours per sample.
			ref::GrainEnvelope<Xorshift> reference{Xorshift{7}};
			reference.Init();
			std::size_t theirs = 0;
			f32 from = 0.f;
			for (std::size_t b = 0; b < 4'800'000 / 12; ++b) {
				reference.Step(density, false, false);
				theirs += std::bit_cast<uint32_t>(reference.from()) != std::bit_cast<uint32_t>(from) ? 1 : 0;
				from = reference.from();
			}
			Control<Grain> grain{{.rate = density / 12.f, .burst_mode = false, .size_ratio = 0.5f, .seed = 7}};
			const std::size_t ours = grains(grain, 4'800'000 / 128, 128);
			to_be_at_most(expect(std::fabs(static_cast<double>(ours) - static_cast<double>(theirs))), 0.05 * static_cast<double>(theirs));
		}
	});
#endif

	it("a seed reproduces the stream", _ {
		Control<Grain> a{{.rate = 0.02f, .burst_mode = false, .size_ratio = 2.f, .seed = 99}};
		Control<Grain> b{{.rate = 0.02f, .burst_mode = false, .size_ratio = 2.f, .seed = 99}};
		Control<Grain> c{{.rate = 0.02f, .burst_mode = false, .size_ratio = 2.f, .seed = 100}};
		bool same = true;
		bool differs = false;
		for (int i = 0; i < 1000; ++i) {
			const fp::GrainControl x = a.advance(128);
			const fp::GrainControl y = b.advance(128);
			const fp::GrainControl z = c.advance(128);
			same = same && std::bit_cast<uint32_t>(x.frequency_ratio) == std::bit_cast<uint32_t>(y.frequency_ratio)
			       && std::bit_cast<uint32_t>(x.amplitude) == std::bit_cast<uint32_t>(y.amplitude);
			differs = differs || std::bit_cast<uint32_t>(x.frequency_ratio) != std::bit_cast<uint32_t>(z.frequency_ratio);
		}
		expect(same).to_be_true();
		expect(differs).to_be_true();
	});

	it("NaN settings clamp", _ {
		constexpr f32 kNaN = std::numeric_limits<f32>::quiet_NaN();
		Control<fp::Decay> nan{{.rate = kNaN}};
		nan.on<&fp::Decay::trigger>(0U);
		Control<fp::Decay> low{{.rate = 0.f}};
		low.on<&fp::Decay::trigger>(0U);
		expect(nan.advance(128)).to_equal(low.advance(128));
		Control<Grain> g_nan{{.rate = kNaN, .burst_mode = false, .size_ratio = kNaN, .seed = 3}};
		Control<Grain> g_low{{.rate = 0.f, .burst_mode = false, .size_ratio = 0.f, .seed = 3}};
		for (int i = 0; i < 100; ++i) {
			const fp::GrainControl x = g_nan.advance(128);
			const fp::GrainControl y = g_low.advance(128);
			expect(std::bit_cast<uint32_t>(x.amplitude)).to_equal(std::bit_cast<uint32_t>(y.amplitude));
			expect(std::isfinite(x.frequency_ratio)).to_be_true();
		}
	});

	it("matches its digest records", _ {
		Control<fp::Decay> decay{{.rate = 0.003f}};
		decay.on<&fp::Decay::trigger>(40U);
		std::vector<f32> d;
		for (int i = 0; i < 64; ++i) {
			d.push_back(decay.advance(128));
		}
		expect(macro::digest(d)).to_equal(records::kDecay);
		Control<Grain> grain{{.rate = 0.003f, .burst_mode = false, .size_ratio = 2.f, .seed = 5}};
		std::vector<f32> g;
		for (int i = 0; i < 256; ++i) {
			if (i == 100) {
				grain.configure({.rate = 0.004f, .burst_mode = true, .size_ratio = 0.3f, .seed = 5});
				grain.on<&Grain::start_burst>(60U);
			}
			const fp::GrainControl v = grain.advance(128);
			g.push_back(v.amplitude);
			g.push_back(v.frequency_ratio);
		}
		expect(macro::digest(g)).to_equal(records::kGrainEnvelope);
	});
});
// clang-format on

DELUGE_SPEC(float_control_envelopes_spec, float_control_envelopes_spec_body)
