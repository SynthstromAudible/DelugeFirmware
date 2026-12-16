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
#include "dsp/core/concepts.h"
#include "dsp/core/fixed_point.h"
#include "dsp/core/sample.h"
#include "dsp/core/types.h"

#include <cstddef>
#include <cstdint>
#include <span>

#include "support/spec_main.h"
#include <cppspec.hpp>

using namespace deluge::dsp;

namespace {

/// A block-rate control signal.
struct Ramp {
	using value_type = q31;
	q31 value = q31::from_raw(0);
	[[nodiscard]] q31 advance(std::size_t n) { return value = add_wrap(value, q31::from_raw(static_cast<int32_t>(n))); }
};
/// Custom verbs, as the transcribed classes have: must satisfy no concept.
struct CustomVerbs {
	using value_type = q31;
	void render_mono(std::span<q31>) {}
};

static_assert(control_generator<Ramp>);
static_assert(!processor<CustomVerbs> && !block_processor<CustomVerbs> && !generator<CustomVerbs>);

} // namespace

// clang-format off
describe control_generator_spec("control_generator", ${
	it("advances a control signal by the samples asked", _ {
		Ramp r;
		expect(r.advance(128).raw()).to_equal(128);
		expect(r.advance(3).raw()).to_equal(131);
	});
});
// clang-format on

DELUGE_SPEC(component_framework_spec, control_generator_spec)
