// What a linked clear leaves of the routes controlling the cleared route's depth, and what a copy of a clip keeps of a
// value a shared baseline pushed past its range. A clear removes the route, not the cables controlling its depth: their
// curves wait dormant in the clip (saved as a1's absent route), duplicating, doubling and shifting the clip keep them,
// and restoring the route plays them. A copy of a clip (an arrangement take's spare is one) holds its whole clip value.

#include "app/hosts.h"
#include "definitions_cxx.hpp"
#include "model/action/action_logger.h"
#include "model/clip/clip_writes.h"
#include "model/clip/instrument_clip.h"
#include "model/edits/clip_edits.h"
#include "model/edits/edit.h"
#include "model/edits/edit_cable.h"
#include "model/edits/multiply_clip.h"
#include "model/edits/param_address_for.h"
#include "model/edits/reversible_edit.h"
#include "model/edits/set_param_value.h"
#include "model/edits/shift_clip.h"
#include "model/edits/write_recorder.h"
#include "model/project_bridge/param_ids.h"
#include "model/project_bridge/patch_cable_words.h"
#include "model/song/song.h"
#include "modulation/action/action_type.h"
#include "modulation/params/lane_publication.h"
#include "modulation/params/param.h"
#include "modulation/params/structure_follow.h"
#include "modulation/patch/patch_cable_set.h"
#include "plugin/types/param.h"
#include "ports/host_ports.h"
#include "ports/session_root.h"
#include "processing/sound/sound_instrument.h"
#include "project/baselines.h"
#include "project/capture_stores.h"
#include "project/doc_output.h"
#include "project/lane_write_scope.h"
#include "project/param_address.h"
#include "project/param_automation.h"
#include "project/param_node.h"
#include "project/topology/ids.h"
#include "project/while_recording.h"

#include "support/layered_songs.h"
#include "support/song_fixture.h"

#include "ui/controls/sink.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "ui/scenes/root_kinds.h"

#include "cppspec.hpp"

import deluge.instruments.classic.params;
import deluge.instruments.classic.patch;

using namespace deluge::ui::scenes;
using namespace deluge::ui::scenes::spec::layered;
namespace project = deluge::project;
namespace params = deluge::modulation::params;
namespace ip = deluge::instruments::classic::params;
using deluge::instruments::classic::patch::CablePolarity;
using deluge::instruments::classic::patch::CableTarget;
using deluge::ui::controls::Resolution;

namespace {

constexpr int32_t kStrength = 0x10000000;
constexpr int32_t kLow = 1 << 27;
constexpr int32_t kHigh = 1 << 29;
constexpr uint32_t kHalf = 768;

/// LFO 2 to the filter frequency: the route a linked clear removes.
const CableTarget kFilter = CableTarget::param(params::LOCAL_LPF_FREQ);
/// The depth of that route, which Envelope 1 controls: a level-2 route.
CableTarget depth_target() {
	return kFilter.add_source(PatchSource::LfoGlobal2);
}

deluge::plugin::ParamId route() {
	return deluge::bridge::cable_depth(PatchSource::LfoGlobal2, kFilter);
}

deluge::plugin::ParamId controller() {
	return deluge::bridge::cable_depth(PatchSource::Envelope1, depth_target());
}

Loaded open(const std::vector<std::string>& clips) {
	Loaded loaded = load(clips);
	deluge::app::change_root(deluge::ui::scenes::root_kind::kSession);
	return loaded;
}

void link(Song& song, const Output& output, bool on = true) {
	{
		const deluge::project::LaneWriteScope seed{deluge::project::LaneWrite::Fresh}; // the spec's seed
		song.project.output_structure
		    .write(*output.id(), deluge::edits::sink<deluge::project::OutputRecords>(song.project))
		    ->track_link = on;
	}
}

void end_step() {
	actionLogger.closeAction(ActionType::PARAM_UNAUTOMATED_VALUE_CHANGE);
}

bool turn_route(const Loaded& loaded, const Clip* clip, int32_t value) {
	const project::ParamAddress address{
	    .owner = loaded.owner, .space = project::ParamSpace::ENGINE, .id = route(), .clip_id = clip->id()};
	const bool done = deluge::ports::host_ports().controls_sink->write_param(address, value, 0, 0, Resolution::Knob);
	end_step();
	return done;
}

const project::DocParamManager* set_of(const Loaded& loaded, uint32_t clip_id) {
	return loaded.song->project.backed_params.find(loaded.owner, clip_id);
}

bool holds_cable(const Loaded& loaded, uint32_t clip_id, deluge::plugin::ParamId depth) {
	const project::DocParamManager* set = set_of(loaded, clip_id);
	return set != nullptr && std::ranges::any_of(set->cables, [&](const project::DocCable& cable) {
		       return deluge::bridge::depthOfCableWord(cable.depth) == depth;
	       });
}

/// The positions of the nodes of the controller's depth curve in @p clip_id's set.
std::vector<uint32_t> curve_of(const Loaded& loaded, uint32_t clip_id) {
	std::vector<uint32_t> out;
	if (const project::DocParamManager* set = set_of(loaded, clip_id)) {
		const auto lane = std::ranges::find(set->cable_depths, controller(), &project::DocCableDepth::depth);
		if (lane != set->cable_depths.end()) {
			for (const project::RelativeParamNode& node : lane->amount.nodes()) {
				out.push_back(node.pos);
			}
		}
	}
	return out;
}

/// The track's route linked at kStrength, clip 1 holding its own cable of it (at the baseline's strength) and the
/// controller of its depth, automated low at 0 and high at the clip's middle; then the route cleared, linked.
bool cleared_with_dormant_curve(Loaded& loaded, bool clear_route = true) {
	Song& song = *loaded.song;
	Clip* clip = loaded.clips[0];
	link(song, *loaded.synth);
	if (!turn_route(loaded, clip, kStrength)) {
		return false;
	}
	link(song, *loaded.synth, false);
	if (!patch(song, loaded.owner, clip, PatchSource::LfoGlobal2, kFilter, kStrength)
	    || !patch(song, loaded.owner, clip, PatchSource::Envelope1, depth_target(), kStrength)) {
		return false;
	}
	end_step();
	// Automated as a region write automates it: low over the clip's first half, high over its second
	const std::optional<deluge::bridge::LaneTarget> lane = deluge::edits::cableDepthLaneForEdit(
	    song, {.owner = loaded.owner, .clip_id = clip->id()}, PatchSource::Envelope1, depth_target());
	const std::optional<project::ParamAddress> address = lane ? deluge::edits::addressFor(*lane) : std::nullopt;
	if (!address) {
		return false;
	}
	deluge::edits::Context ctx{song, song.project};
	for (const auto [pos, value] : {std::pair{0, kLow}, std::pair{static_cast<int32_t>(kHalf), kHigh}}) {
		deluge::edits::SetParamValue write{*address,
		                                   value,
		                                   deluge::project::WhileRecording::Record,
		                                   pos,
		                                   static_cast<int32_t>(kHalf),
		                                   deluge::edits::SetParamValue::Resolve::EXACT};
		if (deluge::edits::apply(ctx, write) != Error::NONE) {
			return false;
		}
	}
	end_step();
	link(song, *loaded.synth);
	return clear_route ? turn_route(loaded, clip, 0) : true;
}

/// Whether @p clip's engine patches Envelope 1 to the route's depth.
bool plays_controller(const Loaded& loaded, Clip* clip) {
	deluge::modulation::followPendingStructure(*loaded.song).finish();
	PatchCableSet* cables = clip->paramManager.getPatchCableSet();
	return cables != nullptr && cables->getPatchCableIndex(PatchSource::Envelope1, depth_target()) != 255;
}

/// A clone of @p clip added to the session; its id.
std::optional<uint32_t> clone(const Loaded& loaded, const Clip* clip) {
	deluge::edits::Context ctx{*loaded.song, loaded.song->project};
	deluge::edits::AddClip add{project::TrackId{*loaded.synth->id()}, deluge::model::ClipList::Session, 0,
	                           project::ClipId{clip->id()}};
	const deluge::project::LaneWriteScope scope{
	    deluge::project::LaneWrite::Unrecorded}; // applied with no step, as edits::apply() with none does
	if (!add.apply(ctx)) {
		return std::nullopt;
	}
	return add.id() ? std::optional{std::to_underlying(*add.id())} : std::nullopt;
}

/// The clip value @p clip_id holds of the filter frequency: its offset over the track's baseline, unclamped.
std::optional<int64_t> held(const Loaded& loaded, uint32_t clip_id) {
	const project::ParamAddress address{
	    .owner = loaded.owner, .space = project::ParamSpace::ENGINE, .id = ip::kLpfFrequency, .clip_id = clip_id};
	const project::DocAutoParam* lane = loaded.song->project.resolve_param(address, deluge::edits::recorder());
	return lane != nullptr
	           ? std::optional{project::clip_value(project::baseline_for(loaded.song->project, address), *lane)}
			   : std::nullopt;
}

} // namespace

// clang-format off
describe track_link_dormant("Track Link (dormant depth curves, copies of whole values)", ${
	it("a linked clear keeps the curve of the route controlling the cleared route's depth", _ {
		Loaded loaded = open({lpf(0x10000000), lpf(0x10000000)});
		expect(loaded.clips.size()).to_equal(std::size_t{2});
		if (loaded.clips.size() != 2) {
			return;
		}
		expect(cleared_with_dormant_curve(loaded)).to_be_true();
		const uint32_t id = loaded.clips[0]->id();
		expect(std::pair{holds_cable(loaded, id, route()), holds_cable(loaded, id, controller())})
		    .to_equal(std::pair{false, true});
		expect(curve_of(loaded, id).empty()).to_equal(false);
		spec::make_current(nullptr);
	});

	it("RestoringARouteDuringPlaybackPlaysItsDepthAutomation: restoring the route plays the dormant curve", _ {
		Loaded loaded = open({lpf(0x10000000), lpf(0x10000000)});
		expect(loaded.clips.size()).to_equal(std::size_t{2});
		if (loaded.clips.size() != 2) {
			return;
		}
		expect(cleared_with_dormant_curve(loaded)).to_be_true();
		const std::vector<uint32_t> curve = curve_of(loaded, loaded.clips[0]->id());
		expect(turn_route(loaded, loaded.clips[1], kStrength)).to_be_true();
		expect(plays_controller(loaded, loaded.clips[0])).to_equal(true);
		expect(curve_of(loaded, loaded.clips[0]->id())).to_equal(curve);
		spec::make_current(nullptr);
	});

	it("DuplicatingAClipKeepsTheDepthCurveOfAClearedRoute", _ {
		Loaded loaded = open({lpf(0x10000000), lpf(0x10000000)});
		expect(loaded.clips.size()).to_equal(std::size_t{2});
		if (loaded.clips.size() != 2) {
			return;
		}
		expect(cleared_with_dormant_curve(loaded)).to_be_true();
		const std::vector<uint32_t> curve = curve_of(loaded, loaded.clips[0]->id());
		const std::optional<uint32_t> copy = clone(loaded, loaded.clips[0]);
		expect(copy.has_value()).to_equal(true);
		if (!copy) {
			return;
		}
		expect(turn_route(loaded, loaded.clips[1], kStrength)).to_be_true();
		expect(curve_of(loaded, *copy)).to_equal(curve);
		expect(curve_of(loaded, loaded.clips[0]->id())).to_equal(curve);
		spec::make_current(nullptr);
	});

	it("DoublingAClipRepeatsTheDepthCurveOfAClearedRoute", _ {
		Loaded loaded = open({lpf(0x10000000), lpf(0x10000000)});
		expect(loaded.clips.size()).to_equal(std::size_t{2});
		if (loaded.clips.size() != 2) {
			return;
		}
		expect(cleared_with_dormant_curve(loaded)).to_be_true();
		const uint32_t length = loaded.clips[0]->loopLength();
		std::vector<uint32_t> doubled = curve_of(loaded, loaded.clips[0]->id());
		expect(doubled.empty()).to_equal(false);
		for (const uint32_t pos : curve_of(loaded, loaded.clips[0]->id())) {
			doubled.push_back(pos + length);
		}
		deluge::edits::Context ctx{*loaded.song, loaded.song->project};
		deluge::edits::MultiplyClip multiply{{loaded.clips[0]->id()}};
		expect(deluge::edits::apply(ctx, multiply, static_cast<Action*>(nullptr))).to_equal(Error::NONE);
		expect(turn_route(loaded, loaded.clips[1], kStrength)).to_be_true();
		expect(curve_of(loaded, loaded.clips[0]->id())).to_equal(doubled);
		spec::make_current(nullptr);
	});

	it("ShiftingAClipMovesARestoredDormantCurveOnce", _ {
		Loaded loaded = open({lpf(0x10000000), lpf(0x10000000)});
		expect(loaded.clips.size()).to_equal(std::size_t{2});
		if (loaded.clips.size() != 2) {
			return;
		}
		expect(cleared_with_dormant_curve(loaded)).to_be_true();
		std::vector<uint32_t> shifted = curve_of(loaded, loaded.clips[0]->id());
		expect(shifted.empty()).to_equal(false);
		for (uint32_t& pos : shifted) {
			pos = (pos + 4) % loaded.clips[0]->loopLength();
		}
		std::ranges::sort(shifted);
		deluge::edits::Context ctx{*loaded.song, loaded.song->project};
		deluge::edits::ShiftClip shift{{loaded.clips[0]->id()}, 4, true, false};
		{
			const deluge::project::LaneWriteScope scope{deluge::project::LaneWrite::Unrecorded}; // applied with no step, as edits::apply() with none does
			expect(shift.apply(ctx).has_value()).to_equal(true);
		}
		expect(turn_route(loaded, loaded.clips[1], kStrength)).to_be_true();
		expect(curve_of(loaded, loaded.clips[0]->id())).to_equal(shifted);
		spec::make_current(nullptr);
	});

	context("an arrangement repeat copies a value a shared-baseline change pushed past its range whole", _ {
		it("RecordingIntoTheArrangementCopiesAClipValuePastItsRangeWhole", _ {
			Loaded loaded = open({lpf(0x7FFF0000), lpf(0x10000000)});
			expect(loaded.clips.size()).to_equal(std::size_t{2});
			if (loaded.clips.size() != 2) {
				return;
			}
			link(*loaded.song, *loaded.synth);
			const project::ParamAddress other{.owner = loaded.owner,
			                                  .space = project::ParamSpace::ENGINE,
			                                  .id = ip::kLpfFrequency,
			                                  .clip_id = loaded.clips[1]->id()};
			const int32_t baseline = loaded.song->project.baselines.param(loaded.owner, ip::kLpfFrequency);
			expect(deluge::ports::host_ports().controls_sink->write_param(other, baseline + kStrength, 0, 0,
			                                                                        Resolution::Knob))
			    .to_be_true();
			end_step();
			const std::optional<int64_t> whole = held(loaded, loaded.clips[0]->id());
			expect(whole.value_or(0)).to_be_greater_than(int64_t{INT32_MAX});
			const std::optional<uint32_t> copy = clone(loaded, loaded.clips[0]);
			expect(copy.has_value()).to_equal(true);
			expect(copy ? held(loaded, *copy) : std::nullopt).to_equal(whole);
			spec::make_current(nullptr);
		});

		it("ArrangementRepeatCopiesAnAutomatedValuePastItsRangeWhole", _ {
			// Clip 1 ramps from 0x7FFF0000 at its start, its curve over a clip value the baseline then pushes past range
			Loaded loaded = open({R"(lpfFrequency="0x7FFF00007FFF0000000000007FFF000080000300")", lpf(0x10000000)});
			expect(loaded.clips.size()).to_equal(std::size_t{2});
			if (loaded.clips.size() != 2) {
				return;
			}
			link(*loaded.song, *loaded.synth);
			const project::ParamAddress other{.owner = loaded.owner,
			                                  .space = project::ParamSpace::ENGINE,
			                                  .id = ip::kLpfFrequency,
			                                  .clip_id = loaded.clips[1]->id()};
			const int32_t baseline = loaded.song->project.baselines.param(loaded.owner, ip::kLpfFrequency);
			expect(deluge::ports::host_ports().controls_sink->write_param(other, baseline + kStrength, 0, 0,
			                                                                        Resolution::Knob))
			    .to_be_true();
			end_step();
			const std::optional<uint32_t> copy = clone(loaded, loaded.clips[0]);
			expect(copy.has_value()).to_equal(true);
			if (!copy) {
				return;
			}
			expect(held(loaded, *copy)).to_equal(held(loaded, loaded.clips[0]->id()));
			const project::ParamAddress source{.owner = loaded.owner,
			                                   .space = project::ParamSpace::ENGINE,
			                                   .id = ip::kLpfFrequency,
			                                   .clip_id = loaded.clips[0]->id()};
			project::ParamAddress copied = source;
			copied.clip_id = *copy;
			const project::DocAutoParam* a = loaded.song->project.resolve_param(source, deluge::edits::recorder());
			const project::DocAutoParam* b = loaded.song->project.resolve_param(copied, deluge::edits::recorder());
			expect(a).not_().to_be_null();
			expect(b).not_().to_be_null();
			if (a != nullptr && b != nullptr) {
				expect(b->nodes().size()).to_equal(a->nodes().size());
			}
			spec::make_current(nullptr);
		});
	});
});
// clang-format on

CPPSPEC_SPEC(track_link_dormant)
