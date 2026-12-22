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

/// @file
/// @brief The physical engine's mode transforms (modal.h's bend_*): each moves a mode's frequency ratio as its formula
/// says, keeps the fundamental where it is, and keeps modes in order.

#include "cppspec.hpp"
#include "dsp/fixed/osc/physical/modal.h"
#include <argon.hpp>
#include <array>
#include <cmath>
#include <functional>
#include <vector>

namespace {

namespace physical = deluge::dsp::fixed::physical;
namespace mi = physical::modal_internal;

using Bend = std::function<Argon<float>(Argon<float>, float)>;

/// @p bend of the single ratio @p r (in lane 0) at @p amount
float apply(const Bend& bend, float r, float amount) {
	return bend(Argon<float>{r}, amount).GetLane<0>();
}

struct Transform {
	const char* name;
	Bend bend;
	mi::BendRange range;
	float identity;
};

const std::array<Transform, 5>& transforms() {
	static const std::array<Transform, 5> all{{
	    {"power", [](Argon<float> r, float a) { return mi::bend_power(r, a); }, mi::kPowerRange, 1.f},
	    {"stiffness", [](Argon<float> r, float a) { return mi::bend_stiffness(r, a); }, mi::kStiffnessRange, 0.f},
	    {"stretch", [](Argon<float> r, float a) { return mi::bend_stretch(r, a); }, mi::kStretchRange, 1.f},
	    {"loading", [](Argon<float> r, float a) { return mi::bend_loading(r, a); }, mi::kLoadingRange, 0.f},
	    {"warp", [](Argon<float> r, float a) { return mi::bend_warp(r, a); }, mi::kWarpRange, 0.f},
	}};
	return all;
}

bool close(float got, float want, float relative) {
	return std::fabs(got - want) <= relative * std::fabs(want);
}

} // namespace

describe physical_transforms(
    "physical mode transforms", $ {
	    it(
	        "bends a ratio as each transform's formula says", _ {
		        const auto check = [&](const Bend& bend, float r, float amount, float want) {
			        expect(close(apply(bend, r, amount), want, 1e-4f)).to_be_true();
		        };
		        const Bend power = [](Argon<float> r, float a) { return mi::bend_power(r, a); };
		        const Bend stiffness = [](Argon<float> r, float a) { return mi::bend_stiffness(r, a); };
		        const Bend stretch = [](Argon<float> r, float a) { return mi::bend_stretch(r, a); };
		        const Bend loading = [](Argon<float> r, float a) { return mi::bend_loading(r, a); };
		        const Bend warp = [](Argon<float> r, float a) { return mi::bend_warp(r, a); };
		        check(power, 2.f, 2.f, 4.f);
		        check(stiffness, 2.f, 1.f, 3.16228f);
		        check(stretch, 3.f, 1.5f, 4.f);
		        check(stretch, 0.5f, 1.5f, 0.353553f);
		        check(loading, 2.f, 0.25f, 1.5f);
		        check(loading, 1.1f, 0.25f, 1.f);
		        check(loading, 0.5f, 0.25f, 0.5f);
		        check(warp, 1.183f, 0.32f, 1.2322f);
		        check(warp, 2.f, 0.9f, 2.f);
		        check(warp, 0.5f, -0.9f, 0.5f);
	        });

	    it(
	        "keeps 1 at 1 at any amount, and near enough leaves ratios at each transform's identity", _ {
		        for (const Transform& t : transforms()) {
			        for (const float amount : {t.range.low, t.range.high}) {
				        expect(std::fabs(apply(t.bend, 1.f, amount) - 1.f) < 1e-6f).to_be_true();
			        }
			        for (const float r : {0.5f, 1.f, 1.004f, 2.514f, 31.87f}) {
				        expect(close(apply(t.bend, r, t.identity), r, 1e-5f)).to_be_true();
			        }
		        }
	        });

	    it(
	        "keeps ratios in order and positive across each transform's range", _ {
		        constexpr int kCount = 4000;
		        for (const Transform& t : transforms()) {
			        for (const float amount : {t.range.low, 0.5f * (t.range.low + t.range.high), t.range.high}) {
				        float previous = 0.f;
				        bool ordered = true;
				        for (int i = 0; i < kCount; i++) {
					        const float r = 0.01f * std::pow(1e5f, static_cast<float>(i) / (kCount - 1));
					        const float out = apply(t.bend, r, amount);
					        ordered = ordered && std::isfinite(out) && out > 0.f && out >= previous;
					        previous = out;
				        }
				        expect(ordered).to_be_true();
			        }
		        }
	        });

	    it(
	        "clamps bends to the ranges where they stay in order", _ {
		        const physical::ModeBends got = mi::clamp_bends({.power = 9.f,
		                                                         .stiffness = -1.f,
		                                                         .stretch = 0.f,
		                                                         .loading = 1.f,
		                                                         .warp = -2.f,
		                                                         .slope = 50.f,
		                                                         .radiation = 50.f});
		        expect(got.power).to_equal(2.f);
		        expect(got.stiffness).to_equal(0.f);
		        expect(got.stretch).to_equal(0.25f);
		        expect(got.loading).to_equal(0.3f);
		        expect(got.warp).to_equal(-0.9f);
		        expect(got.slope).to_equal(10.f);
		        expect(got.radiation).to_equal(20.f);
		        expect(mi::clamp_bends({.radiation = -1.f}).radiation).to_equal(0.f);
		        expect(mi::clamp_bends({.decay = 9.f}).decay).to_equal(4.f);
		        expect(mi::clamp_bends({.decay = 0.f}).decay).to_equal(0.25f);
	        });
    });

CPPSPEC_SPEC(physical_transforms)
