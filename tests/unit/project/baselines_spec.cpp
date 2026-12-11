// Each owner's baselines: the values its clips' params, cable routes and CCs are offsets from. An owner with none for
// a param reads 0, and a route's polarity is kept with its amount.
#include "model_hooks_for_tests.h"
#include "project/baselines.h"
#include "project/param_address.h"
#include "project/song.h"

#include <array>
#include <vector>

#include <cppspec.hpp>
#include <cstdint>

using deluge::plugin::ParamId;
using deluge::project::BackedParamKey;
using deluge::project::Baselines;
using deluge::project::DocCable;
using deluge::project::OwnerId;
using deluge::project::RouteBaseline;

namespace {
constexpr ParamId kVolume{3};
constexpr ParamId kOtherParam{4};
constexpr ParamId kCableDepth{0x40000103};
constexpr uint8_t kCc = 74;
constexpr ParamId kEnvelopeToCutoff{0x40000105};
constexpr ParamId kLfoToPitch{0x40000206};
constexpr ParamId kNewRoute{0x40000307};

/// @brief A set's cable list of @p count distinct routes none of the specs' route ids name.
std::vector<DocCable> cables_of(int count) {
	std::vector<DocCable> cables;
	for (int c = 0; c < count; c++) {
		cables.push_back(DocCable{.depth = ParamId{0x40001000u + static_cast<uint32_t>(c)}, .polarity = 1});
	}
	return cables;
}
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

	it("lists the owner's routes a set lacks, and none at amount 0", _ {
		Baselines baselines;
		const OwnerId synth = OwnerId::instrument(7);
		baselines.by_owner[synth].routes[kEnvelopeToCutoff] = RouteBaseline{.amount = 0x10000000, .polarity = 0};
		baselines.by_owner[synth].routes[kLfoToPitch] = RouteBaseline{.amount = 0, .polarity = 1};
		baselines.by_owner[synth].routes[kCableDepth] = RouteBaseline{.amount = 0x2000, .polarity = 1};
		const std::array held{DocCable{.depth = kCableDepth, .polarity = 1}};
		const auto lacking = deluge::project::routes_lacking(baselines, synth, held);
		expect(lacking.size()).to_equal(std::size_t{1});
		if (lacking.size() != 1) {
			return;
		}
		expect(lacking.at(0).first.value).to_equal(kEnvelopeToCutoff.value);
		expect(lacking.at(0).second.polarity).to_equal(uint8_t{0});
		expect(deluge::project::routes_lacking(baselines, OwnerId::instrument(8), held).size()).to_equal(std::size_t{0});
	});

	it("fits a route while every set of the owner has a slot for it", _ {
		deluge::project::Song song;
		const OwnerId synth = OwnerId::instrument(7);
		song.backed_params.by_owner[BackedParamKey{.owner = synth, .clip_id = 1}].cables = cables_of(31);
		song.backed_params.by_owner[BackedParamKey{.owner = synth, .clip_id = 2}].cables = cables_of(3);
		const std::array added{kNewRoute};
		expect(deluge::project::routes_fit(song, synth, added)).to_equal(true);
		song.backed_params.by_owner[BackedParamKey{.owner = synth, .clip_id = 1}].cables = cables_of(32);
		expect(deluge::project::routes_fit(song, synth, added)).to_equal(false);
		const std::array held{ParamId{0x40001000}};
		expect(deluge::project::routes_fit(song, synth, held)).to_equal(true);
		// the owner's other routes count where a set lacks them
		song.backed_params.by_owner[BackedParamKey{.owner = synth, .clip_id = 1}].cables = cables_of(31);
		song.baselines.by_owner[synth].routes[kLfoToPitch] = RouteBaseline{.amount = 0x100, .polarity = 1};
		expect(deluge::project::routes_fit(song, synth, added)).to_equal(false);
	});

	it("sets a route baseline with its polarity, and erases it at 0", _ {
		deluge::project::Song song;
		const OwnerId synth = OwnerId::instrument(7);
		deluge::project::set_route_baseline(song, synth, kEnvelopeToCutoff, RouteBaseline{.amount = 0x1000, .polarity = 0});
		expect(song.baselines.route(synth, kEnvelopeToCutoff).amount).to_equal(0x1000);
		expect(song.baselines.route(synth, kEnvelopeToCutoff).polarity).to_equal(uint8_t{0});
		deluge::project::set_route_baseline(song, synth, kEnvelopeToCutoff, RouteBaseline{.amount = 0, .polarity = 0});
		expect(song.baselines.by_owner[synth].routes.size()).to_equal(std::size_t{0});
	});

	it("sets a CC baseline, and erases it at 0", _ {
		deluge::project::Song song;
		const OwnerId track = OwnerId::instrument(9);
		deluge::project::set_cc_baseline(song, track, kCc, 100);
		expect(song.baselines.cc(track, kCc)).to_equal(100);
		deluge::project::set_cc_baseline(song, track, kCc, 0);
		expect(song.baselines.by_owner[track].ccs.size()).to_equal(std::size_t{0});
	});

	it("replaces one owner's table, leaving every other owner's", _ {
		deluge::project::Song song;
		const OwnerId synth = OwnerId::instrument(7);
		const OwnerId other = OwnerId::instrument(8);
		song.baselines.by_owner[synth].params[kVolume] = 1;
		song.baselines.by_owner[synth].ccs[kCc] = 2;
		song.baselines.by_owner[other].params[kVolume] = 3;
		deluge::project::DocBaselines table;
		table.params[kOtherParam] = 4;
		deluge::project::replace_baselines(song, synth, std::move(table));
		expect(song.baselines.param(synth, kVolume)).to_equal(0);
		expect(song.baselines.cc(synth, kCc)).to_equal(0);
		expect(song.baselines.param(synth, kOtherParam)).to_equal(4);
		expect(song.baselines.param(other, kVolume)).to_equal(3);
	});
});
// clang-format on

CPPSPEC_SPEC(baselines)
