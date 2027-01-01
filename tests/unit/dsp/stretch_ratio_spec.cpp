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

// The stretch ratios a sample's playback derives (dsp/fixed/timestretch/ratio.cppm): the one that undoes its pitch, its
// manual stretch and its sequence sync, exact within range and saturated, not wrapped, past 32 bits (decision 3 of
// docs/dev/time_stretcher_design.md).

import deluge.dsp.fixed.sample_read;
import deluge.dsp.fixed.timestretch;

#include <cstdint>

#include "support/spec_main.h"
#include <cppspec.hpp>

namespace {
using deluge::dsp::fixed::sample_read::Increment;
using deluge::dsp::fixed::timestretch::Ratio;

/// @return The ratio undoing @p increment against @p neutral, as raw words.
uint32_t ratio_undoing_pitch(uint32_t neutral, uint32_t increment) {
	return deluge::dsp::fixed::timestretch::ratio_undoing_pitch(Increment::from_raw(neutral),
	                                                            Increment::from_raw(increment))
	    .raw();
}
} // namespace

// clang-format off
describe stretch_ratio_spec_body("deluge::dsp::fixed::timestretch's ratios", ${
	it("undoes the pitch exactly within range", _ {
		expect(ratio_undoing_pitch(1u << 24, 1u << 24)).to_equal(1u << 24);
		expect(ratio_undoing_pitch(1u << 24, 1u << 25)).to_equal(1u << 23);
		expect(ratio_undoing_pitch(1u << 24, 65537)).to_equal(4294901760u); // 2^48 / 65537, floored
	});

	it("saturates a ratio past 2^32 instead of wrapping", _ {
		// Past 32 bits the ratio holds at its largest rather than wrapping toward 0 and stalling the sample
		expect(ratio_undoing_pitch(1u << 24, 65536)).to_equal(UINT32_MAX);
		expect(ratio_undoing_pitch(1u << 24, 1)).to_equal(UINT32_MAX);
		expect(deluge::dsp::fixed::timestretch::combined_increment(deluge::dsp::fixed::timestretch::Ratio::from_raw(UINT32_MAX),
		                                         deluge::dsp::fixed::sample_read::Increment::from_raw(1)))
		    .to_equal(uint64_t{255});
	});
	it("scales by the manual stretch exactly within -48..48", _ {
		using deluge::dsp::fixed::timestretch::manual_stretch;
		expect(manual_stretch(Ratio::from_raw(1u << 24), 0).raw()).to_equal(1u << 24);
		expect(manual_stretch(Ratio::from_raw(1u << 24), 12).raw()).to_equal(33554432u);
		expect(manual_stretch(Ratio::from_raw(1u << 24), 1).raw()).to_equal(17774841u);
		expect(manual_stretch(Ratio::from_raw(1u << 24), -48).raw()).to_equal(1048576u);
		expect(manual_stretch(Ratio::from_raw(3u << 23), 12).raw()).to_equal(3u << 24);
	});

	it("clamps a manual stretch outside -48..48", _ {
		using deluge::dsp::fixed::timestretch::manual_stretch;
		expect(manual_stretch(Ratio::from_raw(1u << 24), 60).raw()).to_equal(268435456u);
		expect(manual_stretch(Ratio::from_raw(1u << 24), 127).raw()).to_equal(268435456u);
		expect(manual_stretch(Ratio::from_raw(1u << 24), -60).raw()).to_equal(1048576u);
		expect(manual_stretch(Ratio::from_raw(1u << 24), -128).raw()).to_equal(1048576u);
	});

	it("saturates a manual stretch of a saturated ratio", _ {
		using deluge::dsp::fixed::timestretch::manual_stretch;
		// The product past 32 bits holds at the largest ratio
		expect(manual_stretch(Ratio::from_raw(UINT32_MAX), 12).raw()).to_equal(UINT32_MAX);
	});

	it("fits a sample into a synced note", _ {
		using namespace deluge::dsp::fixed::timestretch;
		expect(note_frames(uint64_t{100} << 32, 10)).to_equal(1000u);
		expect(note_frames((uint64_t{100} << 32) + (uint64_t{1} << 31), 3)).to_equal(301u); // floored
		expect(sync_stretch(2000, 1000).raw()).to_equal(33554432u);
		expect(sync_stretch(1050, 1000).raw()).to_equal(17616076u); // floored
		expect(sync_pitch(Increment::from_raw(1u << 24), 2000, 1000).raw()).to_equal(33554432u);
		expect(undo_pitch(Ratio::from_raw(1u << 25), Increment::from_raw(1u << 24), Increment::from_raw(1u << 25)).raw())
		    .to_equal(1u << 24);
	});

	it("saturates the sync products instead of wrapping", _ {
		using namespace deluge::dsp::fixed::timestretch;
		// A sample 32 times its note, pitched 4 octaves down or up, or fitted into a note of one frame
		expect(undo_pitch(Ratio::from_raw(1u << 29), Increment::from_raw(1u << 24), Increment::from_raw(1u << 20)).raw())
		    .to_equal(UINT32_MAX);
		expect(sync_pitch(Increment::from_raw(1u << 28), 32000, 1000).raw()).to_equal(UINT32_MAX);
		expect(sync_stretch(1000, 1).raw()).to_equal(UINT32_MAX);
	});
});
// clang-format on

DELUGE_SPEC(stretch_ratio_spec, stretch_ratio_spec_body)
