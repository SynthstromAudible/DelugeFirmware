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
#include "processing/sound/effects_plan.h"

#include "cppspec.hpp"

#include <initializer_list>

// What the plan of a sound's effects (processing/sound/effects_plan.h) runs in mono, and where it goes to stereo.

namespace {

constexpr EffectStages stages(std::initializer_list<EffectStage> list) {
	EffectStages set;
	for (EffectStage stage : list) {
		set.set(stage);
	}
	return set;
}

describe effects_plan(
    "Effects plan", $ {
	    using enum EffectStage;

	    it(
	        "leaves everything to the output pass with no effects on, pan included", _ {
		        const EffectsPlan plan = planEffects({}, {}, false, true);
		        expect(plan.on.any()).to_be_false();
		        expect(plan.panFirst).to_be_false();
	        });

	    it(
	        "runs the effects in mono up to the first that needs stereo", _ {
		        const EffectsPlan plan =
		            planEffects(stages({DISTORTION, EQ, DELAY, WIDTH}), stages({DISTORTION, MOD_FX, EQ}), false, false);
		        expect(plan.inMono == stages({DISTORTION, EQ})).to_be_true();
		        expect(plan.on == stages({DISTORTION, EQ, DELAY, WIDTH})).to_be_true();
	        });

	    it(
	        "doesn't go back to mono after an effect that needs stereo", _ {
		        const EffectsPlan plan = planEffects(stages({MOD_FX, EQ}), stages({EQ}), false, false);
		        expect(plan.inMono.any()).to_be_false();
	        });

	    it(
	        "drops the stereo width of a sound still in mono", _ {
		        const EffectsPlan plan = planEffects(stages({EQ, WIDTH}), stages({EQ}), false, false);
		        expect(plan.on == stages({EQ})).to_be_true();
	        });

	    it(
	        "pans before any effect, which puts them all in stereo", _ {
		        const EffectsPlan plan = planEffects(stages({DISTORTION, WIDTH}), stages({DISTORTION}), false, true);
		        expect(plan.panFirst).to_be_true();
		        expect(plan.inMono.any()).to_be_false();
		        expect(plan.on == stages({DISTORTION, WIDTH})).to_be_true();
	        });

	    it(
	        "runs nothing in mono when the voices are in stereo", _ {
		        const EffectsPlan plan = planEffects(stages({DISTORTION, WIDTH}), stages({DISTORTION}), true, false);
		        expect(plan.inMono.any()).to_be_false();
		        expect(plan.panFirst).to_be_false();
		        expect(plan.on == stages({DISTORTION, WIDTH})).to_be_true();
	        });
    });
} // namespace

CPPSPEC_SPEC(effects_plan)
