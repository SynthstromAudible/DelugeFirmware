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

// fp::Terrain, MI's formula wave terrains: each terrain matches MI over a grid, the index interpolates between
// neighbours, indices above 4 clamp, every Poly lane equals its Mono, NaN settings and inputs clamp, a digest pins it.

#include "dsp/core/flush_to_zero.h"
#include "dsp/core/kernel.h"
#include "dsp/core/mono.h"
#include "dsp/core/poly_kernel.h"
#include "dsp/core/sample.h"
#include "dsp/float/shaping/terrain.h"

#include "float_kernel_records.h"
#include "reference_mi_macro.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <limits>
#include <vector>

#include "macro_spec_helpers.h"
#include "support/matchers/value_matchers.h" // IWYU pragma: keep — host: use of undeclared identifier 'to_be_at_most'
#include "support/spec_main.h"
#include <cppspec.hpp>

using namespace deluge::dsp;
namespace ref = deluge::dsp::test::mi_macro_ref;
namespace macro = deluge::dsp::test::macro;

#pragma clang fp contract(off) reassociate(off) reciprocal(off)

namespace {

void set_state(fp::Terrain::State& s, const fp::Terrain::State& to) {
	s = to;
}

struct Grid {
	std::vector<f32> x;
	std::vector<f32> y;
};

/// The 33 × 33 grid over [−1, 1]².
[[nodiscard]] Grid grid() {
	Grid g;
	for (int i = 0; i <= 32; ++i) {
		for (int j = 0; j <= 32; ++j) {
			g.x.push_back(-1.f + (static_cast<f32>(i) / 16.f));
			g.y.push_back(-1.f + (static_cast<f32>(j) / 16.f));
		}
	}
	return g;
}

/// The grid through a Terrain whose index already sits on @p terrain (a flat ramp).
[[nodiscard]] std::vector<f32> over_grid(f32 terrain, const Grid& g) {
	fp::FlushToZero ftz;
	const fp::Terrain::Settings settings{.terrain = terrain};
	Mono<fp::Terrain> t{settings};
	t.on<&set_state>(fp::Terrain::State{.terrain = fp::Terrain::coefficients(settings).terrain});
	std::vector<f32> out(g.x.size());
	t.render_block(fp::Signal{g.x}, fp::Signal{g.y}, fp::Buffer{out});
	return out;
}

} // namespace

// clang-format off
// NOLINTNEXTLINE(cert-err58-cpp,cppcoreguidelines-avoid-non-const-global-variables)
describe float_terrain_spec_body("fp::Terrain", ${
	it("is a Poly-ready mixer", _ {
		expect(mixer_kernel<fp::Terrain>).to_be_true();
		expect(poly_kernel<fp::Terrain>).to_be_true();
	});

	it("each terrain matches MI", _ {
		// MI's table sine is good to 2e-5, and terrains 1 and 2 nest a sine in a divide: 1e-4 holds them.
		const Grid g = grid();
		for (int k = 0; k <= 4; ++k) {
			const std::vector<f32> out = over_grid(static_cast<f32>(k), g);
			f32 worst = 0.f;
			for (std::size_t i = 0; i < out.size(); ++i) {
				worst = std::max(worst, std::fabs(out[i] - ref::Terrain(g.x[i], g.y[i], k)));
			}
			to_be_at_most(expect(worst), 1e-4f);
		}
	});

	it("terrain index interpolates", _ {
		const Grid g = grid();
		for (const f32 terrain : {0.25f, 1.5f, 3.75f}) {
			const std::vector<f32> out = over_grid(terrain, g);
			const auto k = static_cast<int>(terrain);
			const f32 frac = terrain - static_cast<f32>(k);
			f32 worst = 0.f;
			for (std::size_t i = 0; i < out.size(); ++i) {
				const f32 z0 = ref::Terrain(g.x[i], g.y[i], k);
				const f32 z1 = ref::Terrain(g.x[i], g.y[i], k + 1);
				worst = std::max(worst, std::fabs(out[i] - (z0 + ((z1 - z0) * frac))));
			}
			to_be_at_most(expect(worst), 1e-4f);
		}
	});

	it("indices above 4 clamp", _ {
		const Grid g = grid();
		const std::vector<f32> four = over_grid(4.f, g);
		expect(macro::digest(over_grid(6.5f, g))).to_equal(macro::digest(four));
		expect(macro::digest(over_grid(std::numeric_limits<f32>::infinity(), g))).to_equal(macro::digest(four));
	});

	it("a Poly lane equals Mono", _ {
		const auto settings_for = [](std::size_t l, std::size_t b) {
			return fp::Terrain::Settings{.terrain = std::fmod((1.13f * static_cast<f32>(l)) + (0.7f * static_cast<f32>(b)), 4.f)};
		};
		const auto x_for = [](std::size_t l, std::size_t i) { return std::sin(0.011f * static_cast<f32>(i * (l + 1))); };
		const auto y_for = [](std::size_t l, std::size_t i) { return 0.8f * std::cos(0.017f * static_cast<f32>(i + l)); };
		for (const std::size_t block : {128uz, 7uz}) {
			macro::expect_mixer_lanes_equal_mono<fp::Terrain, 2>(self, settings_for, x_for, y_for, block);
			macro::expect_mixer_lanes_equal_mono<fp::Terrain, 4>(self, settings_for, x_for, y_for, block);
		}
	});

	it("NaN settings and inputs clamp", _ {
		fp::FlushToZero ftz;
		constexpr f32 kNaN = std::numeric_limits<f32>::quiet_NaN();
		constexpr f32 kInf = std::numeric_limits<f32>::infinity();
		const Grid g = grid();
		expect(macro::digest(over_grid(kNaN, g))).to_equal(macro::digest(over_grid(0.f, g)));
		Mono<fp::Terrain> t{{.terrain = 2.5f}};
		const std::vector<f32> x{kNaN, kInf, -kInf, 5.f, -5.f, 0.3f};
		const std::vector<f32> y{0.1f, kNaN, kInf, -kInf, 7.f, -0.2f};
		std::vector<f32> out(x.size());
		t.render_block(fp::Signal{x}, fp::Signal{y}, fp::Buffer{out});
		expect(macro::bounded(out, 1.01f)).to_be_true();
	});

	it("matches its digest record", _ {
		fp::FlushToZero ftz;
		Mono<fp::Terrain> t{{.terrain = 0.6f}};
		std::vector<f32> x(1024);
		std::vector<f32> y(1024);
		for (std::size_t i = 0; i < x.size(); ++i) {
			x[i] = std::sin(0.013f * static_cast<f32>(i));
			y[i] = 0.7f * std::cos(0.013f * static_cast<f32>(i));
		}
		std::vector<f32> out(1024);
		t.render_block(fp::Signal{x}.first(512), fp::Signal{y}.first(512), fp::Buffer{out}.first(512));
		t.configure({.terrain = 3.3f});
		for (std::size_t i = 512; i < 1024; i += 100) {
			const std::size_t n = std::min<std::size_t>(100, 1024 - i);
			t.render_block(fp::Signal{x}.subspan(i, n), fp::Signal{y}.subspan(i, n), fp::Buffer{out}.subspan(i, n));
		}
		expect(macro::digest(out)).to_equal(records::kTerrain);
	});
});
// clang-format on

DELUGE_SPEC(float_terrain_spec, float_terrain_spec_body)
