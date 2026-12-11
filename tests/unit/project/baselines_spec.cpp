// Each owner's baselines: the values its clips' params, cable routes and CCs are offsets from. An owner with none for
// a param reads 0, and a route's polarity is kept with its amount.
#include "model_hooks_for_tests.h"
#include "project/baselines.h"
#include "project/param_address.h"

#include <cppspec.hpp>
#include <cstdint>

using deluge::plugin::ParamId;
using deluge::project::Baselines;
using deluge::project::OwnerId;
using deluge::project::RouteBaseline;

namespace {
constexpr ParamId kVolume{3};
constexpr ParamId kOtherParam{4};
constexpr ParamId kCableDepth{0x40000103};
constexpr uint8_t kCc = 74;
} // namespace

// clang-format off
describe baselines("an owner's baselines", ${
	it("reads 0 for a param, route or CC an owner has no baseline for", _ {
		Baselines baselines;
		const OwnerId synth = OwnerId::instrument(7);
		expect(baselines.param(synth, kVolume)).to_equal(0);
		expect(baselines.route(synth, kCableDepth).amount).to_equal(0);
		expect(baselines.cc(synth, kCc)).to_equal(0);
		baselines.by_owner[synth].params[kVolume] = 1234;
		expect(baselines.param(synth, kOtherParam)).to_equal(0);
		expect(baselines.param(OwnerId::instrument(8), kVolume)).to_equal(0);
		expect(baselines.param(synth, kVolume)).to_equal(1234);
	});

	it("keeps a route's polarity with its amount", _ {
		Baselines baselines;
		const OwnerId drum = OwnerId::drum(3);
		baselines.by_owner[drum].routes[kCableDepth] = RouteBaseline{.amount = -5000, .polarity = 0};
		const RouteBaseline route = baselines.route(drum, kCableDepth);
		expect(route.amount).to_equal(-5000);
		expect(route.polarity).to_equal(uint8_t{0});
		expect(baselines.route(drum, ParamId{0x40000104}).polarity).to_equal(uint8_t{1});
	});
});
// clang-format on

CPPSPEC_SPEC(baselines)
