// Each owner's baselines: the values its clips' params, cable routes and CCs are offsets from. An owner with none for
// a param reads 0, and a route's polarity is kept with its amount.
#include "plugin/types/param.h"
#include "project/backed_params.h"
#include "project/baselines.h"
#include "project/document.h"
#include "project/lane_write_scope.h"
#include "project/param_address.h"
#include "project/param_automation.h"
#include "project/parts.h"
#include "project/song.h"
#include "project/topology/ids.h"
#include "project/unrecorded.h"
#include "support/printers/param_state_printer.h"

#include <array>
#include <cstddef>
#include <optional>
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
/// A clip's own set, an audio clip's, on track 2: clip 20.
constexpr uint32_t kAudioClip = 20;
constexpr uint32_t kAudioTrack = 2;

/// @brief Fills @p holder with the sets a load reads: an instrument's clipless set and one clip's set of it, an audio
/// clip's own set, a route only the clipless set holds, and the song's own set, each read over baseline 0.
template <class Holder>
void fill_as_read(Holder& holder) {
	deluge::project::DocParamManager clipless = set_with(offset_lane(100), offset_lane(7));
	clipless.cables.push_back(DocCable{.depth = kCableDepth, .polarity = 0});
	clipless.cable_depths.push_back(deluge::project::DocCableDepth{.depth = kCableDepth, .amount = offset_lane(5)});
	holder.backed_params.put(BackedParamKey{.owner = OwnerId::instrument(1), .clip_id = std::nullopt},
	                         std::move(clipless), deluge::project::kUnrecorded);
	holder.backed_params.put(BackedParamKey{.owner = OwnerId::instrument(1), .clip_id = 10},
	                         set_with(automated(300, 12), offset_lane(7)), deluge::project::kUnrecorded);
	holder.clip_params.put(kAudioClip, set_with(offset_lane(50), offset_lane(0)), deluge::project::kUnrecorded);
	holder.master_params = set_with(offset_lane(77), offset_lane(-3));
}

/// @brief A live song holding fill_as_read()'s sets, its audio clip on its track.
deluge::project::Song song_as_read() {
	deluge::project::Song song;
	fill_as_read(song);
	song.topology.clips[deluge::project::ClipId{kAudioClip}] = {.id = deluge::project::ClipId{kAudioClip},
	                                                            .track = deluge::project::TrackId{kAudioTrack}};
	return song;
}

/// @brief A decoded document holding fill_as_read()'s sets, its audio clip on its track.
deluge::project::SongDocument document_as_read() {
	deluge::project::SongDocument document;
	fill_as_read(document);
	document.clip_order.push_back(
	    {.id = kAudioClip, .track = kAudioTrack, .audio = true, .in_kit = false, .arrangement_only = false});
	return document;
}

ParamId identity_word(ParamId id) {
	return id;
}

/// @brief Instrument 1's table lacks kOtherParam; every other owner's names it.
bool lacks_other_param(const deluge::project::Song& /*song*/, const OwnerId& owner, ParamId id) {
	return owner != OwnerId::instrument(1) || id != kOtherParam;
}

/// @brief Runs the load's layer steps on @p holder, as a load does, inside a load's write scope.
template <class Holder>
void take_layers(Holder& holder) {
	const deluge::project::DefaultWriteScope scope{deluge::project::LaneWrite::Load};
	if constexpr (std::same_as<Holder, deluge::project::Song>) {
		deluge::project::take_baselines(holder, {}, nullptr, nullptr, deluge::project::kUnrecorded);
		deluge::project::pin_lacking_routes(holder, &identity_word, &identity_word, deluge::project::kUnrecorded);
		deluge::project::take_song_baselines(holder, deluge::project::kUnrecorded);
	}
	else {
		deluge::project::take_baselines(holder);
		deluge::project::pin_lacking_routes(holder, &identity_word, &identity_word);
		deluge::project::take_song_baselines(holder);
	}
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
		(*baselines.by_owner.write(synth, deluge::project::kUnrecorded)).params[kVolume] = 1234;
		expect(baselines.param(synth, kOtherParam)).to_equal(0);
		expect(baselines.param(OwnerId::instrument(8), kVolume)).to_equal(0);
		expect(baselines.param(synth, kVolume)).to_equal(1234);
	});

	it("keeps a route's polarity with its amount", _ {
		Baselines baselines;
		const OwnerId drum = OwnerId::drum(3);
		(*baselines.by_owner.write(drum, deluge::project::kUnrecorded)).routes[kCableDepth] = RouteBaseline{.amount = -5000, .polarity = 0};
		const RouteBaseline route = baselines.route(drum, kCableDepth);
		expect(route.amount).to_equal(-5000);
		expect(route.polarity).to_equal(uint8_t{0});
		expect(baselines.route(drum, ParamId{0x40000104}).polarity).to_equal(uint8_t{1});
	});

	it("lists the owner's routes a set lacks, and none at amount 0", _ {
		Baselines baselines;
		const OwnerId synth = OwnerId::instrument(7);
		(*baselines.by_owner.write(synth, deluge::project::kUnrecorded)).routes[kEnvelopeToCutoff] = RouteBaseline{.amount = 0x10000000, .polarity = 0};
		(*baselines.by_owner.write(synth, deluge::project::kUnrecorded)).routes[kLfoToPitch] = RouteBaseline{.amount = 0, .polarity = 1};
		(*baselines.by_owner.write(synth, deluge::project::kUnrecorded)).routes[kCableDepth] = RouteBaseline{.amount = 0x2000, .polarity = 1};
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
		(*song.backed_params.by_owner.write(BackedParamKey{.owner = synth, .clip_id = 1}, deluge::project::kUnrecorded)).cables = cables_of(31);
		(*song.backed_params.by_owner.write(BackedParamKey{.owner = synth, .clip_id = 2}, deluge::project::kUnrecorded)).cables = cables_of(3);
		const std::array added{kNewRoute};
		expect(deluge::project::routes_fit(song, synth, added)).to_equal(true);
		(*song.backed_params.by_owner.write(BackedParamKey{.owner = synth, .clip_id = 1}, deluge::project::kUnrecorded)).cables = cables_of(32);
		expect(deluge::project::routes_fit(song, synth, added)).to_equal(false);
		const std::array held{ParamId{0x40001000}};
		expect(deluge::project::routes_fit(song, synth, held)).to_equal(true);
		// the owner's other routes count where a set lacks them
		(*song.backed_params.by_owner.write(BackedParamKey{.owner = synth, .clip_id = 1}, deluge::project::kUnrecorded)).cables = cables_of(31);
		(*song.baselines.by_owner.write(synth, deluge::project::kUnrecorded)).routes[kLfoToPitch] = RouteBaseline{.amount = 0x100, .polarity = 1};
		expect(deluge::project::routes_fit(song, synth, added)).to_equal(false);
	});

	it("sets a route baseline with its polarity; at 0 it keeps only a polarity other than bipolar", _ {
		deluge::project::Song song;
		const OwnerId synth = OwnerId::instrument(7);
		deluge::project::set_route_baseline(song, synth, kEnvelopeToCutoff, RouteBaseline{.amount = 0x1000, .polarity = 0}, deluge::project::kUnrecorded);
		expect(song.baselines.route(synth, kEnvelopeToCutoff).amount).to_equal(0x1000);
		expect(song.baselines.route(synth, kEnvelopeToCutoff).polarity).to_equal(uint8_t{0});
		// A cleared route keeps the polarity a linked edit recreating it gives it (#5425's)
		deluge::project::set_route_baseline(song, synth, kEnvelopeToCutoff, RouteBaseline{.amount = 0, .polarity = 0}, deluge::project::kUnrecorded);
		expect(std::pair{song.baselines.route(synth, kEnvelopeToCutoff).amount,
		                 song.baselines.route(synth, kEnvelopeToCutoff).polarity})
		    .to_equal(std::pair{0, uint8_t{0}});
		deluge::project::set_route_baseline(song, synth, kEnvelopeToCutoff, RouteBaseline{.amount = 0, .polarity = 1}, deluge::project::kUnrecorded);
		expect((*song.baselines.by_owner.write(synth, deluge::project::kUnrecorded)).routes.size()).to_equal(std::size_t{0});
	});

	it("sets a CC baseline, and erases it at 0", _ {
		deluge::project::Song song;
		const OwnerId track = OwnerId::instrument(9);
		deluge::project::set_cc_baseline(song, track, kCc, 100, deluge::project::kUnrecorded);
		expect(song.baselines.cc(track, kCc)).to_equal(100);
		deluge::project::set_cc_baseline(song, track, kCc, 0, deluge::project::kUnrecorded);
		expect((*song.baselines.by_owner.write(track, deluge::project::kUnrecorded)).ccs.size()).to_equal(std::size_t{0});
	});

	it("a trial copy shares every owner's baselines and copies only the owner it changes", _ {
		deluge::project::Song song;
		const OwnerId synth = OwnerId::instrument(7);
		const OwnerId other = OwnerId::instrument(8);
		deluge::project::set_baseline(song, synth, kVolume, 1, deluge::project::kUnrecorded);
		deluge::project::set_baseline(song, other, kVolume, 3, deluge::project::kUnrecorded);
		const Baselines trial = song.baselines;
		deluge::project::set_baseline(song, synth, kVolume, 2, deluge::project::kUnrecorded);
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
		(*song.baselines.by_owner.write(synth, deluge::project::kUnrecorded)).params[kVolume] = 1;
		(*song.baselines.by_owner.write(synth, deluge::project::kUnrecorded)).ccs[kCc] = 2;
		(*song.baselines.by_owner.write(other, deluge::project::kUnrecorded)).params[kVolume] = 3;
		deluge::project::DocBaselines table;
		table.params[kOtherParam] = 4;
		deluge::project::replace_baselines(song, synth, std::move(table), deluge::project::kUnrecorded);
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
			(*baselines.by_owner.write(synth, deluge::project::kUnrecorded)).routes[kCableDepth] = RouteBaseline{.amount = 0x3000, .polarity = 1};
			(*baselines.by_owner.write(synth, deluge::project::kUnrecorded)).ccs[kCc] = 64;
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
			(*baselines.by_owner.write(synth, deluge::project::kUnrecorded)).params[kVolume] = std::numeric_limits<int32_t>::max();
			deluge::project::DocParamManager set = set_with(offset_lane(int64_t{1} << 40), {});
			expect(deluge::project::reset_offsets(set, baselines, synth)).to_equal(true);
			expect(deluge::project::clip_value(baselines.param(synth, kVolume), set.engine_params[0]->params[0]))
			    .to_equal(int64_t{std::numeric_limits<int32_t>::max()});
		});

		it("moves an automated tempo's clip value to its baseline, keeping its tempos", _ {
			Baselines baselines;
			(*baselines.by_owner.write(OwnerId::song(), deluge::project::kUnrecorded)).params[kVolume] = 0x5000;
			deluge::project::DocAutoParam tempo = automated(0x700, 0x9000);
			tempo.absolute_nodes = true;
			deluge::project::DocParamManager set = set_with(std::move(tempo), {});
			expect(deluge::project::reset_offsets(set, baselines, OwnerId::song())).to_equal(true);
			const deluge::project::DocAutoParam& lane = set.engine_params[0]->params[0];
			expect(deluge::project::clip_value(0x5000, lane)).to_equal(int64_t{0x5000});
			expect(deluge::project::node_value(0x5000, lane, lane.nodes()[0])).to_equal(int64_t{0x9000});
		});
	});
	it("takes the same layers on a decoded document as on the live song", _ {
		deluge::project::Song song = song_as_read();
		deluge::project::SongDocument document = document_as_read();
		take_layers(song);
		take_layers(document);
		expect(document.baselines).to_equal(song.baselines);
		expect(document.backed_params).to_equal(song.backed_params);
		expect(document.clip_params).to_equal(song.clip_params);
		expect(document.master_params).to_equal(song.master_params);
	});

	it("takes each owner's baselines from its first set, a clip's over its track's, and the song's from its own", _ {
		deluge::project::SongDocument document = document_as_read();
		take_layers(document);
		expect(document.baselines.param(OwnerId::instrument(1), kVolume)).to_equal(100);
		expect(document.baselines.param(OwnerId::instrument(kAudioTrack), kVolume)).to_equal(50);
		expect(document.baselines.param(OwnerId::song(), kVolume)).to_equal(77);
		expect(document.baselines.route(OwnerId::instrument(1), kCableDepth))
		    .to_equal(RouteBaseline{.amount = 5, .polarity = 0});
		const auto& clip = *document.backed_params.by_owner.find(BackedParamKey{.owner = OwnerId::instrument(1), .clip_id = 10});
		expect(clip.engine_params[0]->params[0].clip_offset).to_equal(int64_t{200});
		expect(document.master_params.engine_params[0]->params[0].clip_offset).to_equal(int64_t{0});
	});

	it("takes no baseline for a slot the owner's table lacks, its lanes staying over 0", _ {
		deluge::project::Song song = song_as_read();
		const deluge::project::DefaultWriteScope scope{deluge::project::LaneWrite::Load};
		deluge::project::take_baselines(song, {}, nullptr, &lacks_other_param, deluge::project::kUnrecorded);
		expect(song.baselines.of(OwnerId::instrument(1))->params.contains(kOtherParam)).to_be_false();
		expect(song.baselines.param(OwnerId::instrument(1), kVolume)).to_equal(100);
		expect(song.baselines.of(OwnerId::instrument(kAudioTrack))->params.contains(kOtherParam)).to_be_true();
		const auto& clip = *song.backed_params.by_owner.find(BackedParamKey{.owner = OwnerId::instrument(1), .clip_id = 10});
		expect(clip.engine_params[0]->params[0].clip_offset).to_equal(int64_t{200});
		expect(clip.engine_params[0]->params[1].clip_offset).to_equal(int64_t{7});
	});

	it("pins the route a document's clip set lacks, at its baseline less", _ {
		deluge::project::SongDocument document = document_as_read();
		take_layers(document);
		const auto& clip = *document.backed_params.by_owner.find(BackedParamKey{.owner = OwnerId::instrument(1), .clip_id = 10});
		expect(clip.cables).to_equal(std::vector<DocCable>{{.depth = kCableDepth, .polarity = 0}});
		expect(clip.cable_depths.size()).to_equal(std::size_t{1});
		expect(clip.cable_depths.front().amount.clip_offset).to_equal(int64_t{-5});
	});

	it("names a document's audio clip's baseline owner by the clip's track, and none for a clip on no track", _ {
		deluge::project::SongDocument document = document_as_read();
		document.clip_order.push_back({.id = 21, .track = 0, .audio = true, .in_kit = false, .arrangement_only = false});
		expect(deluge::project::baseline_owner_of(document, {.owner = OwnerId::clip(kAudioClip), .clip_id = std::nullopt}))
		    .to_equal(std::optional<OwnerId>{OwnerId::instrument(kAudioTrack)});
		expect(deluge::project::baseline_owner_of(document, {.owner = OwnerId::clip(21), .clip_id = std::nullopt}))
		    .to_equal(std::optional<OwnerId>{});
	});

	it("writes a document's layers inside a load's scope, and counts them outside any", _ {
		deluge::project::SongDocument document = document_as_read(); // the fixture writes its lanes in no scope
		deluge::project::reset_unscoped_record_writes();
		deluge::project::reset_unscoped_lane_writes();
		take_layers(document);
		expect(deluge::project::unscoped_record_writes()).to_equal(0U);
		expect(deluge::project::unscoped_lane_writes()).to_equal(0U);
		deluge::project::SongDocument unscoped = document_as_read();
		deluge::project::reset_unscoped_lane_writes();
		deluge::project::take_baselines(unscoped);
		expect(deluge::project::unscoped_record_writes()).to_be_greater_than(0U);
		deluge::project::reset_unscoped_record_writes();
		deluge::project::reset_unscoped_lane_writes();
	});
});
// clang-format on

CPPSPEC_SPEC(baselines)
