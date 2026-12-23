#include "dsp/core/fast_math.h"

#include "cppspec.hpp"

#include <algorithm>
#include <cmath>

// fast_log2 raises mode ratios to powers (with fast_exp2), so its error is heard in cents: these pin it to a few
// hundredths of a cent across the range ratios can take, and check the points that must not drift.

namespace {

using deluge::dsp::fast_exp2;
using deluge::dsp::fast_log2;

float exp2Of(float x) {
	return fast_exp2(Argon<float>{x}).GetLane<0>();
}

float log2Of(float x) {
	return fast_log2(Argon<float>{x}).GetLane<0>();
}

} // namespace

describe fast_math(
    "Fast math", $ {
	    it(
	        "takes log2 to within 3e-6 of an octave from 0.01 to 1000", _ {
		        constexpr int kPoints = 20000;
		        double worst = 0.;
		        for (int i = 0; i < kPoints; i++) {
			        const double x = 0.01 * std::pow(1e5, i / (kPoints - 1.));
			        const double err = std::abs(static_cast<double>(log2Of(static_cast<float>(x))) - std::log2(x));
			        worst = std::max(worst, err);
		        }
		        expect(worst < 3e-6).to_be_true();
	        });

	    it(
	        "takes log2 of 1 as exactly 0, and of powers of two exactly", _ {
		        expect(log2Of(1.f)).to_equal(0.f);
		        expect(log2Of(2.f)).to_equal(1.f);
		        expect(log2Of(0.5f)).to_equal(-1.f);
		        expect(log2Of(8.f)).to_equal(3.f);
		        expect(log2Of(1.f / 64.f)).to_equal(-6.f);
	        });

	    it(
	        "takes 2^x to within 3e-7 of itself from -125 to 125", _ {
		        constexpr int kPoints = 100000;
		        double worst = 0.;
		        for (int i = 0; i < kPoints; i++) {
			        const auto x = static_cast<float>(-125. + (250. * i / (kPoints - 1.)));
			        worst = std::max(worst, std::abs((exp2Of(x) / std::exp2(static_cast<double>(x))) - 1.));
		        }
		        expect(worst).to_be_less_than(3e-7);
	        });

	    it(
	        "takes 2^x of whole numbers exactly", _ {
		        for (int x = -126; x < 128; x++) {
			        expect(exp2Of(static_cast<float>(x))).to_equal(std::exp2(static_cast<float>(x)));
		        }
	        });

	    it(
	        "stays finite for tiny and huge inputs", _ {
		        for (const float x : {1e-30f, 1e30f}) {
			        const float y = log2Of(x);
			        expect(std::isfinite(y)).to_be_true();
			        expect(std::abs(static_cast<double>(y) - std::log2(static_cast<double>(x))) < 1e-3).to_be_true();
		        }
	        });
    });

CPPSPEC_SPEC(fast_math)
