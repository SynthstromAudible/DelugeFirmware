#include "dsp/fixed/filter/filter_modes.h"
#include "effects/filter_slots.h"
#include "effects/words.h"

#include <cppspec.hpp>

using namespace deluge::effects;
using deluge::dsp::fixed::HighPassSlot;
using deluge::dsp::fixed::LowPassLadderMode;
using deluge::dsp::fixed::LowPassSlot;
using deluge::dsp::fixed::SvfMode;
namespace fixed = deluge::dsp::fixed;

// clang-format off
describe filter_slots("the effects' filter modes and routes as the filter set's slots", ${
	it("runs each low-pass mode in its slot", _ {
		expect(low_pass_slot(LpfMode::Transistor12dB).kind).to_equal(LowPassSlot::Kind::LADDER);
		expect(low_pass_slot(LpfMode::Transistor12dB).ladder).to_equal(LowPassLadderMode::TRANSISTOR_12DB);
		expect(low_pass_slot(LpfMode::Transistor24dB).kind).to_equal(LowPassSlot::Kind::LADDER);
		expect(low_pass_slot(LpfMode::Transistor24dB).ladder).to_equal(LowPassLadderMode::TRANSISTOR_24DB);
		expect(low_pass_slot(LpfMode::Transistor24dBDrive).kind).to_equal(LowPassSlot::Kind::LADDER);
		expect(low_pass_slot(LpfMode::Transistor24dBDrive).ladder)
		    .to_equal(LowPassLadderMode::TRANSISTOR_24DB_DRIVE);
		expect(low_pass_slot(LpfMode::SvfBand).kind).to_equal(LowPassSlot::Kind::SVF);
		expect(low_pass_slot(LpfMode::SvfBand).svf).to_equal(SvfMode::BAND);
		expect(low_pass_slot(LpfMode::SvfNotch).kind).to_equal(LowPassSlot::Kind::SVF);
		expect(low_pass_slot(LpfMode::SvfNotch).svf).to_equal(SvfMode::NOTCH);
		expect(low_pass_slot(LpfMode::Off).kind).to_equal(LowPassSlot::Kind::OFF);
	});
	it("runs each high-pass mode in its slot", _ {
		expect(high_pass_slot(HpfMode::HpLadder).kind).to_equal(HighPassSlot::Kind::LADDER);
		expect(high_pass_slot(HpfMode::SvfBand).kind).to_equal(HighPassSlot::Kind::SVF);
		expect(high_pass_slot(HpfMode::SvfBand).svf).to_equal(SvfMode::BAND);
		expect(high_pass_slot(HpfMode::SvfNotch).kind).to_equal(HighPassSlot::Kind::SVF);
		expect(high_pass_slot(HpfMode::SvfNotch).svf).to_equal(SvfMode::NOTCH);
		expect(high_pass_slot(HpfMode::Off).kind).to_equal(HighPassSlot::Kind::OFF);
	});
	it("keeps each route's order", _ {
		expect(filter_route(FilterRoute::HighToLow)).to_equal(fixed::FilterRoute::HIGH_TO_LOW);
		expect(filter_route(FilterRoute::LowToHigh)).to_equal(fixed::FilterRoute::LOW_TO_HIGH);
		expect(filter_route(FilterRoute::Parallel)).to_equal(fixed::FilterRoute::PARALLEL);
	});
});
// clang-format on

CPPSPEC_SPEC(filter_slots)
