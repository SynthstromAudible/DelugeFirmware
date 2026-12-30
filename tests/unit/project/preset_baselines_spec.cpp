// A preset save's tables and the sets it moves (#5425's "What moves"; its tests/unit/parameters
// SavingPresetRebasesClipsWithoutChangingScalarOrCurve, SavingAPresetWhichReplacesARouteFitsAFullClip,
// SavingAPresetWhoseRouteAFullClipLacksIsTooManyPatchCables).

#include "plugin/types/param.h"
#include "project/backed_params.h"
#include "project/baselines.h"
#include "project/owner_key.h"
#include "project/param_address.h"
#include "project/param_automation.h"
#include "project/preset_baselines.h"
#include "project/song.h"
#include "project/unrecorded.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <tuple>
#include <utility>
#include <vector>

#include <cppspec.hpp>

using deluge::plugin::ParamId;
using deluge::project::BackedParamKey;
using deluge::project::DocAutoParam;
using deluge::project::DocCable;
using deluge::project::DocCableDepth;
using deluge::project::DocParamManager;
using deluge::project::DocParamSet;
using deluge::project::OwnerId;
using deluge::project::OwnerKey;
using deluge::project::RebaseRefusal;
using deluge::project::RouteBaseline;
using deluge::project::WrittenValues;

namespace {

/// A lane with no nodes whose clip offset is @p offset.
deluge::project::DocAutoParam offset_lane(int64_t offset) {
	deluge::project::DocAutoParam lane;
	lane.clip_offset = offset;
	return lane;
}

/// What @p rebase refused, or none where it was prepared.
template <class Rebase>
std::optional<RebaseRefusal> refusal_of(const Rebase& rebase) {
	return rebase ? std::nullopt : std::optional{rebase.error()};
}
constexpr ParamId kVolume{3};
constexpr ParamId kOtherParam{4};
constexpr ParamId kRoute{0x40000105};
constexpr ParamId kReplacement{0x40000206};
constexpr uint8_t kCc = 74;
constexpr uint8_t kOtherCc = 1;
constexpr int32_t kStrength = 0x10000000;

/// @brief A lane at @p offset holding one node at 0, @p node_offset from its reference.
DocAutoParam automated(int64_t offset, int64_t node_offset) {
	DocAutoParam lane;
	lane.clip_offset = offset;
	const int32_t i = lane.write_nodes().insertSorted(0).value_or(-1);
	lane.write_nodes()[i].set_offset(node_offset);
	return lane;
}

/// @brief A set of one block from @p kVolume holding @p volume, as a clip's would.
DocParamManager set_with(DocAutoParam volume) {
	DocParamManager set;
	set.engine_params[0] = DocParamSet{.first = kVolume, .params = {std::move(volume), DocAutoParam{}}};
	return set;
}

/// @brief @p count cables of routes no leg names.
std::vector<DocCable> cables_of(int count) {
	std::vector<DocCable> cables;
	for (int c = 0; c < count; c++) {
		cables.push_back(DocCable{.depth = ParamId{0x40001000u + static_cast<uint32_t>(c)}, .polarity = 1});
	}
	return cables;
}

DocParamManager& set_of(deluge::project::Song& song, OwnerId owner, uint32_t clip) {
	return (*song.backed_params.by_owner.write(BackedParamKey{.owner = owner, .clip_id = clip},
	                                           deluge::project::kUnrecorded));
}

const DocAutoParam& volume_of(deluge::project::Song& song, OwnerId owner, uint32_t clip) {
	return set_of(song, owner, clip).engine_params[0]->params[0];
}
} // namespace

// clang-format off
describe preset_baselines("a preset save's baselines", ${
	const OwnerId synth = OwnerId::instrument(7);

	it("takes written values as baselines", _ {
		deluge::project::DocBaselines now;
		now.params[kVolume] = 100;
		now.params[kOtherParam] = 7;
		WrittenValues written;
		written.param(synth, kVolume, 145);
		const deluge::project::DocBaselines after = deluge::project::preset_baselines(now, written.owners[synth]);
		expect(std::pair{after.params.at(kVolume), after.params.at(kOtherParam)}).to_equal(std::pair{145, 7});
	});

	it("erases a route not written, or written at 0", _ {
		deluge::project::DocBaselines now;
		now.routes[kRoute] = RouteBaseline{.amount = kStrength, .polarity = 1};
		now.routes[kReplacement] = RouteBaseline{.amount = kStrength, .polarity = 1};
		WrittenValues written;
		written.route(synth, kReplacement, RouteBaseline{.amount = 0, .polarity = 1});
		const deluge::project::DocBaselines after = deluge::project::preset_baselines(now, written.owners[synth]);
		expect(after.routes.size()).to_equal(std::size_t{0});
	});

	it("a route keeps the polarity written", _ {
		deluge::project::DocBaselines now;
		now.routes[kRoute] = RouteBaseline{.amount = kStrength, .polarity = 1};
		WrittenValues written;
		written.route(synth, kRoute, RouteBaseline{.amount = 3 * kStrength, .polarity = 0});
		const deluge::project::DocBaselines after = deluge::project::preset_baselines(now, written.owners[synth]);
		const RouteBaseline route = after.routes.at(kRoute);
		expect(std::pair{route.amount, route.polarity}).to_equal(std::pair{3 * kStrength, uint8_t{0}});
	});

	it("makes the CCs written nonzero the CC table", _ {
		deluge::project::DocBaselines now;
		now.ccs[kCc] = 100;
		now.ccs[kOtherCc] = 20;
		WrittenValues written;
		written.cc(synth, kCc, 0);
		written.cc(synth, uint8_t{7}, 90);
		const deluge::project::DocBaselines after = deluge::project::preset_baselines(now, written.owners[synth]);
		expect(after.ccs.size()).to_equal(std::size_t{1});
		expect(after.ccs.at(uint8_t{7})).to_equal(90);
	});

	context("moving an owner's sets", _ {
		it("the saved clip keeps its values, the others move", _ {
			deluge::project::Song song;
			const OwnerId unrelated = OwnerId::instrument(8);
			(*song.baselines.by_owner.write(synth, deluge::project::kUnrecorded)).params[kVolume] = 100;
			(*song.baselines.by_owner.write(unrelated, deluge::project::kUnrecorded)).params[kVolume] = 50;
			set_of(song, synth, 1) = set_with(automated(25, 10));
			set_of(song, synth, 2) = set_with(offset_lane(-40));
			set_of(song, unrelated, 3) = set_with(offset_lane(10));
			WrittenValues written;
			written.param(synth, kVolume, 125);
			const std::array kept{OwnerKey{.owner = synth, .clip_id = 1}};
			auto rebase = deluge::project::prepare_preset_rebase(song, written, kept);
			expect(refusal_of(rebase)).to_equal(std::optional<RebaseRefusal>{});
			if (!rebase) {
				return;
			}
			deluge::project::apply_preset_rebase(song, std::move(*rebase), deluge::project::kUnrecorded);
			expect(song.baselines.param(synth, kVolume)).to_equal(125);
			const DocAutoParam& saved = volume_of(song, synth, 1);
			expect(std::pair{deluge::project::clip_value(125, saved), saved.nodes()[0].offset()})
			    .to_equal(std::pair{int64_t{125}, int64_t{10}});
			expect(deluge::project::clip_value(125, volume_of(song, synth, 2))).to_equal(int64_t{85});
			expect(deluge::project::clip_value(50, volume_of(song, unrelated, 3))).to_equal(int64_t{60});
		});

		it("the saved clip keeps a value past the range", _ {
			deluge::project::Song song;
			constexpr int32_t kMax = std::numeric_limits<int32_t>::max();
			(*song.baselines.by_owner.write(synth, deluge::project::kUnrecorded)).params[kVolume] = kMax - 100;
			set_of(song, synth, 1) = set_with(offset_lane(600));
			WrittenValues written;
			written.param(synth, kVolume, kMax);
			const std::array kept{OwnerKey{.owner = synth, .clip_id = 1}};
			auto rebase = deluge::project::prepare_preset_rebase(song, written, kept);
			expect(refusal_of(rebase)).to_equal(std::optional<RebaseRefusal>{});
			if (!rebase) {
				return;
			}
			deluge::project::apply_preset_rebase(song, std::move(*rebase), deluge::project::kUnrecorded);
			expect(deluge::project::clip_value(kMax, volume_of(song, synth, 1))).to_equal(int64_t{kMax} + 500);
		});

		it("refuses a route a full clip lacks, changing nothing", _ {
			deluge::project::Song song;
			set_of(song, synth, 1).cables = {DocCable{.depth = kRoute, .polarity = 1}};
			set_of(song, synth, 1).cable_depths = {DocCableDepth{.depth = kRoute, .amount = offset_lane(kStrength)}};
			set_of(song, synth, 2).cables = cables_of(32);
			WrittenValues written;
			written.route(synth, kRoute, RouteBaseline{.amount = kStrength, .polarity = 1});
			const std::array kept{OwnerKey{.owner = synth, .clip_id = 1}};
			const auto rebase = deluge::project::prepare_preset_rebase(song, written, kept);
			expect(refusal_of(rebase)).to_equal(std::optional{RebaseRefusal::TooManyRoutes});
			expect(song.baselines.route(synth, kRoute).amount).to_equal(0);
		});

		it("a set loaded over full refuses only a move that pushes it further over", _ {
			deluge::project::Song song;
			(*song.baselines.by_owner.write(synth, deluge::project::kUnrecorded)).routes[kRoute] = RouteBaseline{.amount = kStrength, .polarity = 1};
			set_of(song, synth, 1) = set_with(DocAutoParam{});
			// Clip 2 holds 32 cables of its own and lacks the route: it patches 33 as loaded
			set_of(song, synth, 2).cables = cables_of(32);
			expect(deluge::project::patched_count(song.baselines, synth, set_of(song, synth, 2).cables))
			    .to_equal(std::size_t{33});
			const std::array kept{OwnerKey{.owner = synth, .clip_id = 1}};
			WrittenValues same;
			same.param(synth, kVolume, 100);
			same.route(synth, kRoute, RouteBaseline{.amount = kStrength, .polarity = 1});
			expect(refusal_of(deluge::project::prepare_preset_rebase(song, same, kept)))
			    .to_equal(std::optional<RebaseRefusal>{});
			WrittenValues more = same;
			more.route(synth, kReplacement, RouteBaseline{.amount = kStrength, .polarity = 1});
			expect(refusal_of(deluge::project::prepare_preset_rebase(song, more, kept)))
			    .to_equal(std::optional{RebaseRefusal::TooManyRoutes});
		});

		it("a route replaced fits a full clip", _ {
			deluge::project::Song song;
			(*song.baselines.by_owner.write(synth, deluge::project::kUnrecorded)).routes[kRoute] = RouteBaseline{.amount = kStrength, .polarity = 1};
			set_of(song, synth, 1).cables = {DocCable{.depth = kReplacement, .polarity = 1}};
			set_of(song, synth, 1).cable_depths = {
			    DocCableDepth{.depth = kReplacement, .amount = offset_lane(kStrength)}};
			set_of(song, synth, 2).cables = cables_of(31);
			WrittenValues written;
			written.route(synth, kReplacement, RouteBaseline{.amount = kStrength, .polarity = 1});
			const std::array kept{OwnerKey{.owner = synth, .clip_id = 1}};
			auto rebase = deluge::project::prepare_preset_rebase(song, written, kept);
			expect(refusal_of(rebase)).to_equal(std::optional<RebaseRefusal>{});
			if (!rebase) {
				return;
			}
			deluge::project::apply_preset_rebase(song, std::move(*rebase), deluge::project::kUnrecorded);
			expect(std::pair{song.baselines.route(synth, kReplacement).amount, song.baselines.route(synth, kRoute).amount})
			    .to_equal(std::pair{kStrength, 0});
			expect(deluge::project::routes_lacking(song.baselines, synth, set_of(song, synth, 2).cables).size())
			    .to_equal(std::size_t{1});
		});

		it("a route zeroed frees a full clip's slot for a route added", _ {
			deluge::project::Song song;
			(*song.baselines.by_owner.write(synth, deluge::project::kUnrecorded)).routes[kRoute] = RouteBaseline{.amount = kStrength, .polarity = 1};
			set_of(song, synth, 1) = set_with(DocAutoParam{});
			// Clip 2 is full, one of its slots the route the save zeroes, held at no offset
			std::vector<DocCable> full = cables_of(31);
			full.push_back(DocCable{.depth = kRoute, .polarity = 1});
			set_of(song, synth, 2).cables = full;
			set_of(song, synth, 2).cable_depths = {DocCableDepth{.depth = kRoute, .amount = {}}};
			WrittenValues written;
			written.route(synth, kRoute, RouteBaseline{.amount = 0, .polarity = 1});
			written.route(synth, kReplacement, RouteBaseline{.amount = kStrength, .polarity = 1});
			const std::array kept{OwnerKey{.owner = synth, .clip_id = 1}};
			auto rebase = deluge::project::prepare_preset_rebase(song, written, kept);
			expect(refusal_of(rebase)).to_equal(std::optional<RebaseRefusal>{});
			if (!rebase) {
				return;
			}
			deluge::project::apply_preset_rebase(song, std::move(*rebase), deluge::project::kUnrecorded);
			expect(std::pair{song.baselines.route(synth, kReplacement).amount, song.baselines.route(synth, kRoute).amount})
			    .to_equal(std::pair{kStrength, 0});
			expect(std::pair{set_of(song, synth, 2).cables.size(),
			                 deluge::project::routes_lacking(song.baselines, synth, set_of(song, synth, 2).cables).size()})
			    .to_equal(std::pair{std::size_t{31}, std::size_t{1}});
		});

		it("keeps each owner's values written in any order, the last write of a param winning", _ {
			const OwnerId other = OwnerId::instrument(9);
			WrittenValues written;
			written.param(synth, kVolume, 1);
			written.param(other, kVolume, 2);
			written.param(synth, kOtherParam, 3);
			written.param(synth, kVolume, 4);
			written.cc(other, kCc, 5);
			written.cc(other, kCc, 6);
			expect(std::tuple{written.owners[synth].params[kVolume], written.owners[synth].params[kOtherParam],
			                  written.owners[other].params[kVolume], written.owners[other].ccs[kCc]})
			    .to_equal(std::tuple{4, 3, 2, 6});
		});

		it("drops a cable at offset 0 whose route the save clears, and keeps an automated one", _ {
			deluge::project::Song song;
			const OwnerId other = OwnerId::instrument(9);
			(*song.baselines.by_owner.write(synth, deluge::project::kUnrecorded)).routes[kRoute] = RouteBaseline{.amount = kStrength, .polarity = 1};
			(*song.baselines.by_owner.write(synth, deluge::project::kUnrecorded)).routes[kReplacement] = RouteBaseline{.amount = kStrength, .polarity = 1};
			set_of(song, synth, 1) = set_with(DocAutoParam{});
			set_of(song, synth, 2).cables = {DocCable{.depth = kRoute, .polarity = 1},
			                                 DocCable{.depth = kReplacement, .polarity = 1}};
			set_of(song, synth, 2).cable_depths = {DocCableDepth{.depth = kRoute, .amount = {}},
			                                       DocCableDepth{.depth = kReplacement, .amount = automated(0, 5)}};
			set_of(song, other, 4).cables = {DocCable{.depth = kRoute, .polarity = 1}};
			WrittenValues written;
			written.param(synth, kVolume, 0);
			const std::array kept{OwnerKey{.owner = synth, .clip_id = 1}};
			auto rebase = deluge::project::prepare_preset_rebase(song, written, kept);
			expect(refusal_of(rebase)).to_equal(std::optional<RebaseRefusal>{});
			if (!rebase) {
				return;
			}
			deluge::project::apply_preset_rebase(song, std::move(*rebase), deluge::project::kUnrecorded);
			expect(set_of(song, synth, 2).cables.size()).to_equal(std::size_t{1});
			expect(set_of(song, synth, 2).cables.at(0).depth.value).to_equal(kReplacement.value);
			expect(set_of(song, synth, 2).cable_depths.size()).to_equal(std::size_t{1});
			expect(set_of(song, other, 4).cables.size()).to_equal(std::size_t{1});
		});

		it("moves a MIDI track's CCs, the saved clip keeping its values", _ {
			deluge::project::Song song;
			(*song.baselines.by_owner.write(synth, deluge::project::kUnrecorded)).ccs[kCc] = 100;
			set_of(song, synth, 1).midi_params = {deluge::project::DocMidiParam{.cc = kCc, .param = offset_lane(-30)}};
			set_of(song, synth, 2).midi_params = {deluge::project::DocMidiParam{.cc = kCc, .param = offset_lane(5)}};
			WrittenValues written;
			written.cc(synth, kCc, 70);
			written.cc(synth, kOtherCc, 20);
			const std::array kept{OwnerKey{.owner = synth, .clip_id = 1}};
			auto rebase = deluge::project::prepare_preset_rebase(song, written, kept);
			expect(refusal_of(rebase)).to_equal(std::optional<RebaseRefusal>{});
			if (!rebase) {
				return;
			}
			deluge::project::apply_preset_rebase(song, std::move(*rebase), deluge::project::kUnrecorded);
			expect(std::pair{song.baselines.cc(synth, kCc), song.baselines.cc(synth, kOtherCc)}).to_equal(std::pair{70, 20});
			const auto value_of = [&](uint32_t clip) {
				const auto& ccs = set_of(song, synth, clip).midi_params;
				const auto lane = std::ranges::find(ccs, kCc, &deluge::project::DocMidiParam::cc);
				return lane != ccs.end() ? deluge::project::clip_value(70, lane->param) : int64_t{-1};
			};
			expect(std::pair{value_of(1), value_of(2)}).to_equal(std::pair{int64_t{70}, int64_t{75}});
		});

		it("gives each clip lacking a saved CC its entry at offset 0", _ {
			deluge::project::Song song;
			set_of(song, synth, 1).midi_params = {deluge::project::DocMidiParam{.cc = kCc, .param = offset_lane(70)}};
			set_of(song, synth, 2).midi_params = {deluge::project::DocMidiParam{.cc = kOtherCc, .param = offset_lane(5)}};
			WrittenValues written;
			written.cc(synth, kCc, 70);
			const std::array kept{OwnerKey{.owner = synth, .clip_id = 1}};
			auto rebase = deluge::project::prepare_preset_rebase(song, written, kept);
			expect(refusal_of(rebase)).to_equal(std::optional<RebaseRefusal>{});
			if (!rebase) {
				return;
			}
			deluge::project::apply_preset_rebase(song, std::move(*rebase), deluge::project::kUnrecorded);
			const auto& ccs = set_of(song, synth, 2).midi_params;
			expect(ccs.size()).to_equal(std::size_t{2});
			const auto gained = std::ranges::find(ccs, kCc, &deluge::project::DocMidiParam::cc);
			expect(gained != ccs.end() ? gained->param.clip_offset : int64_t{-1}).to_equal(int64_t{0});
			expect(set_of(song, synth, 1).midi_params.size()).to_equal(std::size_t{1});
		});
	});
});
// clang-format on

CPPSPEC_SPEC(preset_baselines)
