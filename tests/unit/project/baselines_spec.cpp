// Each owner's baselines: the values its clips' params, cable routes and CCs are offsets from. An owner with none for
// a param reads 0, and a route's polarity is kept with its amount.
#include "model_hooks_for_tests.h"
#include "plugin/types/param.h"
#include "project/backed_params.h"
#include "project/baselines.h"
#include "project/param_address.h"
#include "project/param_automation.h"
#include "project/param_layers.h"
#include "project/parts.h"
#include "project/song.h"

#include <array>
#include <cstddef>
#include <vector>

#include <cstdint>
#include <limits>
#include <utility>

#include <cppspec.hpp>

using deluge::plugin::ParamId;
using deluge::project::BackedParamKey;
using deluge::project::Baselines;
using deluge::project::DocBaselines;
using deluge::project::DocCable;
using deluge::project::OwnerId;
using deluge::project::RouteBaseline;

namespace {

/// A lane with no nodes whose clip offset is @p offset.
deluge::project::DocAutoParam offset_lane(int64_t offset) {
	deluge::project::DocAutoParam lane;
	lane.clip_offset = offset;
	return lane;
}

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

/// @brief A lane at @p offset holding one node at 0, @p node_offset from its reference.
deluge::project::DocAutoParam automated(int64_t offset, int64_t node_offset) {
	deluge::project::DocAutoParam lane;
	lane.clip_offset = offset;
	const int32_t i = lane.write_nodes().insertSorted(0).value_or(-1);
	lane.write_nodes()[i].set_offset(node_offset);
	return lane;
}

/// @brief A set of one block from @p kVolume holding @p volume and @p other, as a clip's would.
deluge::project::DocParamManager set_with(deluge::project::DocAutoParam volume, deluge::project::DocAutoParam other) {
	deluge::project::DocParamManager set;
	set.engine_params[0] =
	    deluge::project::DocParamSet{.first = kVolume, .params = {std::move(volume), std::move(other)}};
	return set;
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
		(*baselines.by_owner.write(synth)).params[kVolume] = 1234;
		expect(baselines.param(synth, kOtherParam)).to_equal(0);
		expect(baselines.param(OwnerId::instrument(8), kVolume)).to_equal(0);
		expect(baselines.param(synth, kVolume)).to_equal(1234);
	});

	it("keeps a route's polarity with its amount", _ {
		Baselines baselines;
		const OwnerId drum = OwnerId::drum(3);
		(*baselines.by_owner.write(drum)).routes[kCableDepth] = RouteBaseline{.amount = -5000, .polarity = 0};
		const RouteBaseline route = baselines.route(drum, kCableDepth);
		expect(route.amount).to_equal(-5000);
		expect(route.polarity).to_equal(uint8_t{0});
		expect(baselines.route(drum, ParamId{0x40000104}).polarity).to_equal(uint8_t{1});
	});

	it("lists the owner's routes a set lacks, and none at amount 0", _ {
		Baselines baselines;
		const OwnerId synth = OwnerId::instrument(7);
		(*baselines.by_owner.write(synth)).routes[kEnvelopeToCutoff] = RouteBaseline{.amount = 0x10000000, .polarity = 0};
		(*baselines.by_owner.write(synth)).routes[kLfoToPitch] = RouteBaseline{.amount = 0, .polarity = 1};
		(*baselines.by_owner.write(synth)).routes[kCableDepth] = RouteBaseline{.amount = 0x2000, .polarity = 1};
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
		(*song.baselines.by_owner.write(synth)).routes[kLfoToPitch] = RouteBaseline{.amount = 0x100, .polarity = 1};
		expect(deluge::project::routes_fit(song, synth, added)).to_equal(false);
	});

	it("sets a route baseline with its polarity; at 0 it keeps only a polarity other than bipolar", _ {
		deluge::project::Song song;
		const OwnerId synth = OwnerId::instrument(7);
		deluge::project::set_route_baseline(song, synth, kEnvelopeToCutoff, RouteBaseline{.amount = 0x1000, .polarity = 0});
		expect(song.baselines.route(synth, kEnvelopeToCutoff).amount).to_equal(0x1000);
		expect(song.baselines.route(synth, kEnvelopeToCutoff).polarity).to_equal(uint8_t{0});
		// A cleared route keeps the polarity a linked edit recreating it gives it (#5425's)
		deluge::project::set_route_baseline(song, synth, kEnvelopeToCutoff, RouteBaseline{.amount = 0, .polarity = 0});
		expect(std::pair{song.baselines.route(synth, kEnvelopeToCutoff).amount,
		                 song.baselines.route(synth, kEnvelopeToCutoff).polarity})
		    .to_equal(std::pair{0, uint8_t{0}});
		deluge::project::set_route_baseline(song, synth, kEnvelopeToCutoff, RouteBaseline{.amount = 0, .polarity = 1});
		expect((*song.baselines.by_owner.write(synth)).routes.size()).to_equal(std::size_t{0});
	});

	it("sets a CC baseline, and erases it at 0", _ {
		deluge::project::Song song;
		const OwnerId track = OwnerId::instrument(9);
		deluge::project::set_cc_baseline(song, track, kCc, 100);
		expect(song.baselines.cc(track, kCc)).to_equal(100);
		deluge::project::set_cc_baseline(song, track, kCc, 0);
		expect((*song.baselines.by_owner.write(track)).ccs.size()).to_equal(std::size_t{0});
	});

	it("a trial copy shares every owner's baselines and copies only the owner it changes", _ {
		deluge::project::Song song;
		const OwnerId synth = OwnerId::instrument(7);
		const OwnerId other = OwnerId::instrument(8);
		deluge::project::set_baseline(song, synth, kVolume, 1);
		deluge::project::set_baseline(song, other, kVolume, 3);
		const Baselines trial = song.baselines;
		deluge::project::set_baseline(song, synth, kVolume, 2);
		expect(std::pair{trial.by_owner.version(other).get(), trial.param(synth, kVolume)})
		    .to_equal(std::pair{song.baselines.by_owner.version(other).get(), 1});
		expect(song.baselines.param(synth, kVolume)).to_equal(2);
	});

	it("an undo of one param's baseline keeps another set since, and refuses one set again since", _ {
		DocBaselines before;
		before.params[kVolume] = 1;
		DocBaselines after = before;
		after.params[kVolume] = 2;
		DocBaselines current = after;
		current.params[kOtherParam] = 5;
		const auto undone = deluge::project::restore3(before, after, current);
		expect(undone.has_value()).to_be_true();
		std::vector<std::pair<uint32_t, int32_t>> params;
		for (const auto& [id, value] : undone->params) {
			params.emplace_back(id.value, value);
		}
		expect(params).to_equal(std::vector<std::pair<uint32_t, int32_t>>{{kVolume.value, 1}, {kOtherParam.value, 5}});
		current.params[kVolume] = 3;
		expect(deluge::project::restore3(before, after, current).has_value()).to_be_false();
	});

	it("replaces one owner's table, leaving every other owner's", _ {
		deluge::project::Song song;
		const OwnerId synth = OwnerId::instrument(7);
		const OwnerId other = OwnerId::instrument(8);
		(*song.baselines.by_owner.write(synth)).params[kVolume] = 1;
		(*song.baselines.by_owner.write(synth)).ccs[kCc] = 2;
		(*song.baselines.by_owner.write(other)).params[kVolume] = 3;
		deluge::project::DocBaselines table;
		table.params[kOtherParam] = 4;
		deluge::project::replace_baselines(song, synth, std::move(table));
		expect(song.baselines.param(synth, kVolume)).to_equal(0);
		expect(song.baselines.cc(synth, kCc)).to_equal(0);
		expect(song.baselines.param(synth, kOtherParam)).to_equal(4);
		expect(song.baselines.param(other, kVolume)).to_equal(3);
	});
	context("returning a set's values to its owner's baselines", _ {
		const OwnerId synth = OwnerId::instrument(7);

		it("zeroes each clip offset, keeping nodes", _ {
			Baselines baselines;
			deluge::project::DocParamManager set = set_with(automated(0x1000, 0x40), offset_lane(-5));
			expect(deluge::project::reset_offsets(set, baselines, synth)).to_equal(true);
			const deluge::project::DocParamSet& block = *set.engine_params[0];
			expect(block.params[0].clip_offset).to_equal(int64_t{0});
			expect(block.params[0].nodes().size()).to_equal(std::size_t{1});
			expect(block.params[0].nodes()[0].offset()).to_equal(int64_t{0x40});
			expect(block.params[1].clip_offset).to_equal(int64_t{0});
			expect(deluge::project::reset_offsets(set, baselines, synth)).to_equal(false);
		});

		it("removes an unautomated route the owner lacks, and a CC it lacks", _ {
			Baselines baselines;
			deluge::project::DocParamManager set;
			set.cables = {DocCable{.depth = kCableDepth, .polarity = 0}};
			set.cable_depths = {deluge::project::DocCableDepth{.depth = kCableDepth, .amount = offset_lane(0x2000)}};
			set.midi_params = {deluge::project::DocMidiParam{.cc = kCc, .param = offset_lane(9)}};
			expect(deluge::project::reset_offsets(set, baselines, synth)).to_equal(true);
			expect(set.cables.size()).to_equal(std::size_t{0});
			expect(set.cable_depths.size()).to_equal(std::size_t{0});
			expect(set.midi_params.size()).to_equal(std::size_t{0});
		});

		it("keeps a route the owner holds, with the clip's polarity, at offset 0", _ {
			Baselines baselines;
			(*baselines.by_owner.write(synth)).routes[kCableDepth] = RouteBaseline{.amount = 0x3000, .polarity = 1};
			(*baselines.by_owner.write(synth)).ccs[kCc] = 64;
			deluge::project::DocParamManager set;
			set.cables = {DocCable{.depth = kCableDepth, .polarity = 0}};
			set.cable_depths = {deluge::project::DocCableDepth{.depth = kCableDepth, .amount = offset_lane(0x2000)}};
			set.midi_params = {deluge::project::DocMidiParam{.cc = kCc, .param = offset_lane(9)}};
			expect(deluge::project::reset_offsets(set, baselines, synth)).to_equal(true);
			expect(set.cables.size()).to_equal(std::size_t{1});
			expect(std::pair{set.cables.at(0).depth.value, set.cables.at(0).polarity})
			    .to_equal(std::pair{kCableDepth.value, uint8_t{0}});
			expect(set.cable_depths.size()).to_equal(std::size_t{1});
			expect(set.cable_depths.at(0).amount.clip_offset).to_equal(int64_t{0});
			expect(set.midi_params.size()).to_equal(std::size_t{1});
			expect(set.midi_params.at(0).param.clip_offset).to_equal(int64_t{0});
		});

		it("keeps an automated route's curve", _ {
			Baselines baselines;
			deluge::project::DocParamManager set;
			set.cables = {DocCable{.depth = kCableDepth, .polarity = 1}};
			set.cable_depths = {deluge::project::DocCableDepth{.depth = kCableDepth, .amount = automated(0x2000, 0x100)}};
			expect(deluge::project::reset_offsets(set, baselines, synth)).to_equal(true);
			expect(set.cables.size()).to_equal(std::size_t{1});
			expect(set.cable_depths.size()).to_equal(std::size_t{1});
			expect(set.cable_depths.at(0).amount.clip_offset).to_equal(int64_t{0});
			expect(set.cable_depths.at(0).amount.nodes()[0].offset()).to_equal(int64_t{0x100});
		});

		it("leaves expression and arp alone", _ {
			Baselines baselines;
			deluge::project::DocParamManager set;
			set.expression = deluge::project::DocParamSet{.first = ParamId{0}, .params = {offset_lane(7)}};
			set.arp = deluge::project::DocParamSet{.first = ParamId{0}, .params = {offset_lane(8)}};
			expect(deluge::project::reset_offsets(set, baselines, synth)).to_equal(false);
			expect(set.expression->params[0].clip_offset).to_equal(int64_t{7});
			expect(set.arp->params[0].clip_offset).to_equal(int64_t{8});
		});

		it("brings an overshooting offset to the baseline", _ {
			Baselines baselines;
			(*baselines.by_owner.write(synth)).params[kVolume] = std::numeric_limits<int32_t>::max();
			deluge::project::DocParamManager set = set_with(offset_lane(int64_t{1} << 40), {});
			expect(deluge::project::reset_offsets(set, baselines, synth)).to_equal(true);
			expect(deluge::project::clip_value(baselines.param(synth, kVolume), set.engine_params[0]->params[0]))
			    .to_equal(int64_t{std::numeric_limits<int32_t>::max()});
		});

		it("moves an automated tempo's clip value to its baseline, keeping its tempos", _ {
			Baselines baselines;
			(*baselines.by_owner.write(OwnerId::song())).params[kVolume] = 0x5000;
			deluge::project::DocAutoParam tempo = automated(0x700, 0x9000);
			tempo.absolute_nodes = true;
			deluge::project::DocParamManager set = set_with(std::move(tempo), {});
			expect(deluge::project::reset_offsets(set, baselines, OwnerId::song())).to_equal(true);
			const deluge::project::DocAutoParam& lane = set.engine_params[0]->params[0];
			expect(deluge::project::clip_value(0x5000, lane)).to_equal(int64_t{0x5000});
			expect(deluge::project::node_value(0x5000, lane, lane.nodes()[0])).to_equal(int64_t{0x9000});
		});
	});
});
// clang-format on

CPPSPEC_SPEC(baselines)
