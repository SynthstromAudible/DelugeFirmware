/*
 * Copyright © 2026 Mark Adams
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
#include "dsp/stereo_width.h"

#include "cppspec.hpp"

#include <cmath>
#include <cstdint>
#include <vector>

// The stereo width any effect chain can use (dsp/stereo_width.h): it leaves the mid untouched at every setting, so the
// mono sum never changes, and scales the side from nothing at the bottom of its range to double at the top.

namespace {

namespace width = deluge::dsp;

/// 0 dBFS of the song render domain, and a tenth of it
constexpr q31_t kFullScale = 1 << 24;
constexpr q31_t kMonoLevel = kFullScale / 10;

describe stereo_width(
    "Stereo width", $ {
	    it(
	        "leaves the buffer alone at zero", _ {
		        std::vector<StereoSample> buffer{{.l = 123456, .r = -654321}, {.l = -7, .r = 9}};
		        const auto original = buffer;
		        width::renderStereoWidth(buffer, 0);
		        for (size_t i = 0; i < buffer.size(); i++) {
			        expect(buffer[i].l).to_equal(original[i].l);
			        expect(buffer[i].r).to_equal(original[i].r);
		        }
	        });

	    it(
	        "keeps the mono sum exactly, at every width", _ {
		        // A sine on the left, and something unrelated to it on the right
		        std::vector<StereoSample> original(256);
		        for (size_t i = 0; i < original.size(); i++) {
			        original[i].l = (q31_t)(kFullScale * std::sin(6.283185307179586 * 440. * i / 44100.));
			        original[i].r = (q31_t)(i * 100001) - 12345678;
		        }
		        for (int32_t width = -width::kMaxStereoWidth; width <= width::kMaxStereoWidth; width++) {
			        auto buffer = original;
			        width::renderStereoWidth(buffer, width);
			        for (size_t i = 0; i < buffer.size(); i++) {
				        expect(buffer[i].l + buffer[i].r).to_equal(original[i].l + original[i].r);
			        }
		        }
	        });

	    it(
	        "scales the side from nothing at the bottom to double at the top", _ {
		        const StereoSample in{.l = 6000000, .r = -2000000};
		        const double inSide = double(in.l) - in.r;
		        for (int32_t width = -width::kMaxStereoWidth; width <= width::kMaxStereoWidth; width++) {
			        std::vector<StereoSample> buffer(4, in);
			        width::renderStereoWidth(buffer, width);
			        const double wanted = inSide * (1. + double(width) / width::kMaxStereoWidth);
			        expect(double(buffer[0].l) - buffer[0].r).to_be_between(wanted - 4, wanted + 4);
		        }
	        });

	    it(
	        "leaves a mono signal mono", _ {
		        std::vector<StereoSample> mono(8, StereoSample{.l = kMonoLevel, .r = kMonoLevel});
		        width::renderStereoWidth(mono, width::kMaxStereoWidth);
		        expect(mono[0].l).to_equal(kMonoLevel);
		        expect(mono[0].r).to_equal(kMonoLevel);
	        });

	    it(
	        "puts a hard-panned signal in the middle at the bottom", _ {
		        std::vector<StereoSample> panned(8, StereoSample{.l = 8000000, .r = 0});
		        width::renderStereoWidth(panned, -width::kMaxStereoWidth);
		        expect(panned[0].l).to_be_between(3999998, 4000002);
		        expect(panned[0].r).to_be_between(3999998, 4000002);
	        });
    });

} // namespace

CPPSPEC_SPEC(stereo_width)
