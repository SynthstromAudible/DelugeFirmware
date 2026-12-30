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
/// @brief A physical voice's params as the engine takes them (model/voice/physical_source_setup.h): each source's
/// exciter and resonator, its damping and output level, whether its exciter is part of the note, and the routing.

#include "cppspec.hpp"
#include "model/voice/physical_source_setup.h"
#include <array>
#include <cstdint>

namespace {

namespace glue = physical_source_setup;
using glue::Exciter;
using glue::Resonator;
using glue::Routing;
using glue::SourceSetup;

/// The bottom of a hybrid param's final values (getFinalParameterValueHybrid()): a pulse width menu's bottom
constexpr int32_t kHybridBottom = -(1 << 30);
/// Its top, 4 short of 2^30, which converts to the float 2^30
constexpr int32_t kHybridTop = (1 << 30) - 4;

/// A voice's final values of the params the engine reads, in the runs ParamRows points at
struct Values {
	std::array<int32_t, 4> oscillators{}; ///< Osc 1's pulse width, osc 2's, osc 1's wave index, osc 2's
	std::array<int32_t, 4> shapes{};      ///< Modulator 1's feedback, modulator 2's, carrier 1's, carrier 2's
	std::array<int32_t, 2> warperPitches{1 << 24, 1 << 24}; ///< Modulator 1's pitch adjust, modulator 2's: none
	std::array<int32_t, 2> warperLevels{};                  ///< Modulator 1's volume, modulator 2's
	std::array<int32_t, 2> warperTimbres{};                 ///< Modulator 1's pulse width, modulator 2's

	[[nodiscard]] paired_source_setup::ParamRows rows() const {
		return {.oscillators = oscillators.data(),
		        .shapes = shapes.data(),
		        .warperPitches = warperPitches.data(),
		        .warperLevels = warperLevels.data(),
		        .warperTimbres = warperTimbres.data()};
	}
};

/// A pluck into a string and a strike into a bar, each resonator at ratio 1.00
PairedSourceBlock pluckedStringStruckBar() {
	return glue::blockFor({OscType::SAW, OscType::SINE}, {AnalogWarpType::STRING, AnalogWarpType::BAR}, {100, 100});
}

/// Both sources' setups for a block of @p values, as a voice sets them up
std::array<SourceSetup, 2> setups(const Values& values) {
	const PairedSourceBlock block = pluckedStringStruckBar();
	const paired_source_setup::PairedSourceEndpoints endpoints =
	    paired_source_setup::sourceEndpoints(values.rows(), block);
	std::array<SourceSetup, 2> result{};
	for (int32_t s = 0; s < 2; s++) {
		glue::setUpSource(result[s], block, endpoints, {.start = 0.f, .end = 0.f}, s);
	}
	return result;
}

} // namespace

describe physical_glue(
    "physical voice setup", $ {
	    it(
	        "damps a resonator from none at its pulse width's bottom to fully at its top, a quarter in the middle", _ {
		        Values values{};
		        values.warperTimbres = {kHybridBottom, kHybridTop};
		        std::array<SourceSetup, 2> both = setups(values);
		        expect(both[0].resonator_params.colour).to_equal(0.f);
		        expect(both[1].resonator_params.colour).to_equal(1.f);
		        values.warperTimbres = {0, 0};
		        both = setups(values);
		        expect(both[0].resonator_params.colour).to_equal(0.25f);
		        expect(both[1].resonator_params.colour).to_equal(0.25f);
		        // The pulse width itself goes on as the resonator's timbre
		        expect(both[0].resonator_params.timbre).to_equal(0.f);
	        });

	    it(
	        "hears a resonator at level 1 at its level's top, and at 0 for anything below 0", _ {
		        Values values{};
		        values.warperLevels = {static_cast<int32_t>(paired_source_setup::kFullLevel), -(1 << 20)};
		        const std::array<SourceSetup, 2> both = setups(values);
		        expect(both[0].level).to_equal(1.f);
		        expect(both[1].level).to_equal(0.f);
		        expect(glue::levelFor(-0.5f)).to_equal(0.f);
		        expect(glue::levelFor(0.5f)).to_equal(0.5f);
	        });

	    it(
	        "takes each source's exciter and resonator from its osc's and modulator's types", _ {
		        const std::array<SourceSetup, 2> both = setups(Values{});
		        expect(both[0].exciter == Exciter::PLUCK).to_be_true();
		        expect(both[0].resonator == Resonator::STRING).to_be_true();
		        expect(both[1].exciter == Exciter::STRIKE).to_be_true();
		        expect(both[1].resonator == Resonator::BAR).to_be_true();
		        expect(both[0].ratio).to_equal(1.f);
		        // A part's own are left out until it places its source
		        for (const SourceSetup& setup : both) {
			        expect(setup.exciter_on).to_be_false();
			        expect(setup.increment).to_equal(0u);
			        expect(setup.state == nullptr).to_be_true();
			        expect(setup.line == nullptr).to_be_true();
		        }
	        });

	    it(
	        "turns a source's exciter on while its source is active, and off while the routing keeps only its "
	        "resonator",
	        _ {
		        std::array<SourceSetup, 2> both = setups(Values{});
		        glue::SourceState state{};
		        std::array<float, 8> line{};
		        glue::placeSource(both[0], true, 1234u, &state, line.data());
		        expect(both[0].exciter_on).to_be_true();
		        expect(both[0].increment).to_equal(1234u);
		        expect(both[0].state == &state).to_be_true();
		        expect(both[0].line == line.data()).to_be_true();
		        glue::placeSource(both[0], false, 1234u, &state, nullptr);
		        expect(both[0].exciter_on).to_be_false();
		        expect(both[0].state == &state).to_be_true();
		        glue::placeSource(both[0], true, 0u, nullptr, nullptr);
		        expect(both[0].state == nullptr).to_be_true();
	        });

	    it(
	        "passes each routing to the engine as the one of the same name", _ {
		        expect(glue::routingFor(PhysicalRouting::PAIRS) == Routing::PAIRS).to_be_true();
		        expect(glue::routingFor(PhysicalRouting::CHAIN) == Routing::CHAIN).to_be_true();
		        expect(glue::routingFor(PhysicalRouting::PARALLEL) == Routing::PARALLEL).to_be_true();
	        });

	    it(
	        "plays the virtual analog mode's warp types as OFF, as the menus take them", _ {
		        for (const AnalogWarpType type :
		             {AnalogWarpType::OFF, AnalogWarpType::FM, AnalogWarpType::SYNC, AnalogWarpType::RING,
		              AnalogWarpType::PHASE_DISTORTION, AnalogWarpType::STRING, AnalogWarpType::BAR,
		              AnalogWarpType::BELL, AnalogWarpType::DRUM}) {
			        const bool on = glue::resonatorFor(type) != Resonator::OFF;
			        expect(on).to_equal(static_cast<int32_t>(type) >= kNumAnalogWarpTypes);
			        // A resonator's controls show (its level among them) for just the types that play as one
			        expect(modulatorControlApplies(SynthMode::PHYSICAL, type, WarperControl::LEVEL)).to_equal(on);
		        }
	        });
    });

CPPSPEC_SPEC(physical_glue)
