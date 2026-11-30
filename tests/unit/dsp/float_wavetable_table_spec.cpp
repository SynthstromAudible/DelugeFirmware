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

// The float wavetable's geometry: T0's frame-major layout (the probe's, byte for byte), the frame counts and frame-axis
// cutoffs per kind, and each band's harmonics.

#include "dsp/float/osc/saw_bands.h"
#include "dsp/float/osc/wavetable_probe.h"
#include "dsp/float/wavetable/table.h"

#include <cppspec.hpp>
#include <cstddef>
#include <cstdint>

#include "support/spec_main.h"

using namespace deluge::dsp;
using namespace deluge::dsp::fp;
using wavetable::Kind;

// clang-format off
describe float_wavetable_table_spec_body("float wavetable table", ${
	it("lays a table out as the probe does", _ {
		for (uint32_t frames : {uint32_t{1}, uint32_t{6}, uint32_t{64}, uint32_t{256}}) {
			expect(2 * wavetable::table_samples(frames)).to_equal(wt_probe::table_bytes(frames));
			for (std::size_t b = 0; b < kSawBands; ++b) {
				expect(2 * wavetable::band_offset(frames, b)).to_equal(wt_probe::band_offset_bytes(frames, b));
			}
		}
	});
	it("counts frames per kind", _ {
		expect(wavetable::frames_for(Kind::PLAIN, 1)).to_equal(uint32_t{1});
		expect(wavetable::frames_for(Kind::PLAIN, 6)).to_equal(uint32_t{6});
		expect(wavetable::frames_for(Kind::PLAIN, 300)).to_equal(uint32_t{256});
		expect(wavetable::frames_for(Kind::ROTATING, 1)).to_equal(uint32_t{1});
		expect(wavetable::frames_for(Kind::ROTATING, 6)).to_equal(uint32_t{64});
		expect(wavetable::frames_for(Kind::ROTATING, 100)).to_equal(uint32_t{100});
		expect(wavetable::frames_for(Kind::ROTATING, 300)).to_equal(uint32_t{256});
	});
	it("cuts the frame axis per kind", _ {
		expect(wavetable::frame_cutoff(Kind::ROTATING, 8)).to_equal(4.f);
		expect(wavetable::frame_cutoff(Kind::ROTATING, 64)).to_equal(8.f);
		expect(wavetable::frame_cutoff(Kind::ROTATING, 256)).to_equal(32.f);
		expect(wavetable::frame_cutoff(Kind::ROTATING, 300)).to_equal(32.f);
		expect(wavetable::frame_cutoff(Kind::PLAIN, 300)).to_equal(128.f);
		expect(wavetable::frame_cutoff(Kind::PLAIN, 64)).to_equal(0.f);
		expect(wavetable::frame_cutoff(Kind::ROTATING, 1)).to_equal(0.f);
	});
	it("keeps each band's harmonics", _ {
		expect(wavetable::top_harmonic(0)).to_equal(std::size_t{1023});
		expect(wavetable::top_harmonic(1)).to_equal(std::size_t{512});
		expect(wavetable::top_harmonic(10)).to_equal(std::size_t{1});
	});
});
// clang-format on
DELUGE_SPEC(float_wavetable_table_spec, float_wavetable_table_spec_body)
