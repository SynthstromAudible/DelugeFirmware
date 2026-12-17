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

// fixed::SquareCluster: each square's frequency, the output's levels, and MI's six hat squares exactly.

#include "dsp/core/fixed_point.h"
#include "dsp/core/kernel.h"
#include "dsp/core/sample.h"
#include "dsp/fixed/osc/square_cluster.h"

#include "analog_drum_kernel_records.h"
#include "analog_drum_spec_helpers.h"
#include "dsp/core/mono.h"
#include "reference_mi_drums.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <span>
#include <type_traits>
#include <vector>

#include "support/matchers/value_matchers.h" // IWYU pragma: keep — host: use of undeclared identifier 'to_be_at_most'
#include "support/spec_main.h"
#include <cppspec.hpp>

using namespace deluge::dsp;
using namespace deluge::dsp::fixed;
using namespace deluge::dsp::test::analog_drum;
namespace ref = deluge::dsp::test::mi_drums_ref;

namespace {

static_assert(generator_kernel<SquareCluster<1>>);
static_assert(generator_kernel<SquareCluster<6>>);
static_assert(!std::is_polymorphic_v<SquareCluster<6>>);

constexpr f32 kRate = 48000.F;
/// MI's hat squares in its phase order, Hz: its increments are these at 48 kHz, truncated.
constexpr std::array<f32, 6> kHatHz{540.F, 800.F, 414.F, 607.F, 740.F, 1050.F};

template <std::size_t N>
std::vector<Q<27>> render(Mono<SquareCluster<N>>& m, std::size_t n) {
	std::vector<Q<27>> out(n);
	for (std::size_t i = 0; i < n; i += 128) {
		m.render_block(std::span{out}.subspan(i, std::min<std::size_t>(128, n - i)));
	}
	return out;
}

} // namespace

// clang-format off
describe fixed_square_cluster_spec_body("fixed::SquareCluster, naive summed squares", ${
	it("each square runs at its frequency", _ {
		for (const f32 hz : {100.F, 1000.F, 4321.F}) {
			Mono<SquareCluster<1>> m{{.hz = {hz}, .level = q<27>(1.0), .sample_rate = kRate}};
			const std::vector<Q<27>> out = render(m, 48000);
			int rising = 0;
			for (std::size_t i = 1; i < out.size(); ++i) {
				rising += out[i - 1] == Q<27>{} && out[i] != Q<27>{} ? 1 : 0;
			}
			to_be_at_most(expect(std::abs(rising - static_cast<int>(hz))), 1);
		}
	});

	it("the output counts the high squares", _ {
		const Q<27> level = q<27>(0.25);
		Mono<SquareCluster<6>> m{{.hz = kHatHz, .level = level, .sample_rate = 44100.F}};
		std::array<bool, 7> seen{};
		for (const Q<27> y : render(m, 44100)) {
			bool on_grid = false;
			for (int k = 0; k <= 6; ++k) {
				if (y.raw() == k * level.raw()) {
					on_grid = true;
					seen[static_cast<std::size_t>(k)] = true;
				}
			}
			expect(on_grid).to_be_true();
		}
		for (const bool s : seen) {
			expect(s).to_be_true();
		}
	});

	it("matches MI's hat squares exactly", _ {
		Mono<SquareCluster<6>> m{{.hz = kHatHz, .level = from_mi(4096), .sample_rate = kRate}};
		const std::vector<Q<27>> out = render(m, 48000);
		std::array<uint32_t, 6> phase{};
		for (const Q<27> y : out) {
			int32_t sum = 0;
			for (std::size_t k = 0; k < 6; ++k) {
				phase[k] += ref::HighHat::kIncrements[k];
				sum += static_cast<int32_t>(phase[k] >> 31);
			}
			expect(y).to_equal(from_mi(sum << 12));
		}
	});

	it("records", _ {
		Mono<SquareCluster<6>> m{{.hz = kHatHz, .level = q<27>(0.3), .sample_rate = 44100.F}};
		const std::vector<Q<27>> out = render(m, 4800);
		expect(digest(raws<27>(out))).to_equal(records::kSquareCluster6);
	});
});
// clang-format on

DELUGE_SPEC(fixed_square_cluster_spec, fixed_square_cluster_spec_body)
