// Lane and param-set edits undo by their step's pairs alone: a clip value turn, a Track Link turn, a set's reset and
// an expression set made for a write keep no way back of their own.

#include "definitions_cxx.hpp"
#include "gui/ui/ui.h"
#include "gui/views/session_root.h"
#include "host/chains/params.h"
#include "model/action/action.h"
#include "model/action/action_logger.h"
#include "model/action/history.h"
#include "model/baselines.h"
#include "model/control_write.h"
#include "model/edits/cable_model.h"
#include "model/edits/edit.h"
#include "model/edits/reversible_edit.h"
#include "model/edits/set_clip_value.h"
#include "model/edits/write_recorder.h"
#include "model/project_bridge/param_ids.h"
#include "model/project_bridge/patch_cable_words.h"
#include "model/song/song.h"
#include "modulation/action/action_type.h"
#include "modulation/params/param.h"
#include "modulation/patch/patch_cable.h"
#include "project/baselines.h"
#include "project/capture_stores.h"
#include "project/edit_guard.h"
#include "project/lane_write_scope.h"
#include "project/param_address.h"
#include "project/param_automation.h"
#include "project/param_node.h"
#include "project/while_recording.h"

#include "support/layered_songs.h"
#include "support/popup_capture.h"
#include "support/song_fixture.h"
#include "support/step_records.h"

#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <string>
#include <vector>

#include "cppspec.hpp"

import deluge.instruments.classic.params;
import deluge.instruments.classic.patch;

using namespace deluge::ui::scenes;
using namespace deluge::ui::scenes::spec::layered;
using deluge::model::ControlSource;
using deluge::ui::scenes::spec::inverses_in;
namespace project = deluge::project;
namespace ip = deluge::instruments::classic::params;
namespace params = deluge::modulation::params;
using deluge::instruments::classic::patch::CablePolarity;
using deluge::instruments::classic::patch::CableTarget;

namespace {

constexpr int32_t k = 1 << 28;
constexpr PatchSource kSource = PatchSource::Envelope1;
const CableTarget kResonance = CableTarget::param(params::LOCAL_LPF_RESONANCE);

struct Node {
	int32_t pos;
	int64_t offset;
};

Loaded open(const std::vector<std::string>& clips) {
	Loaded loaded = load(clips);
	changeRootUI(&sessionView); // undo opens steps only on a root view
	return loaded;
}

project::ParamAddress lpf_of(const Loaded& loaded, const Clip* clip) {
	return {
	    .owner = loaded.owner, .space = project::ParamSpace::ENGINE, .id = ip::kLpfFrequency, .clip_id = clip->id()};
}

project::ParamAddress route_of(const Loaded& loaded, const Clip* clip) {
	return {.owner = loaded.owner,
	        .space = project::ParamSpace::ENGINE,
	        .id = deluge::bridge::cable_depth(kSource, kResonance),
	        .clip_id = clip->id()};
}

/// Give @p address's lane the clip value @p clip_value and @p nodes, as a file would hold them.
void seed(Song& song, const project::ParamAddress& address, int64_t clip_value, const std::vector<Node>& nodes) {
	const project::EditGuard guard{project::ModelEdit::ParamStore};
	const project::LaneWriteScope scope{project::LaneWrite::Load}; // the song's seed: no step holds it
	project::DocAutoParam* lane = song.project.resolve_param(address, deluge::edits::recorder());
	if (lane == nullptr) {
		return;
	}
	project::set_clip_value(*lane, project::baseline_for(song.project, address), clip_value);
	lane->write_nodes().clear();
	for (const Node& node : nodes) {
		if (const auto at = lane->write_nodes().insertSorted(node.pos)) {
			lane->write_nodes()[*at].set_offset(node.offset);
		}
	}
}

std::optional<int64_t> clip_value_of(Song& song, const project::ParamAddress& address) {
	const project::DocAutoParam* lane = song.project.resolve_param(address, deluge::edits::recorder());
	return lane != nullptr ? std::optional{project::clip_value(project::baseline_for(song.project, address), *lane)}
	                       : std::nullopt;
}

/// A synth clip whose filter has baseline 100, clip value 125 and two nodes: a control edits its clip value.
Loaded fixture() {
	Loaded loaded = open({lpf(0x20000000)});
	if (loaded.clips.size() == 1) {
		{
			const project::LaneWriteScope fresh{project::LaneWrite::Fresh}; // the spec's seed
			deluge::model::set_baseline(*loaded.song, loaded.owner, ip::kLpfFrequency, 100);
		}
		seed(*loaded.song, lpf_of(loaded, loaded.clips[0]), 125, {{0, 10}, {16, 30}});
	}
	return loaded;
}

/// A gold knob's turn of @p address to @p value.
Error turn(Song& song, const project::ParamAddress& address, int64_t value) {
	return deluge::model::control_write(song, {.address = address, .value = value, .source = ControlSource::Knob}, {},
	                                    project::WhileRecording::Record);
}

/// SetClipValue in the param-change step, as a control's write applies it.
Error set(Song& song, const project::ParamAddress& address, int64_t value) {
	deluge::edits::Context ctx{song, song.project};
	deluge::edits::SetClipValue edit{address, value};
	return deluge::edits::apply(ctx, edit,
	                            deluge::edits::StepOpening{.type = ActionType::PARAM_UNAUTOMATED_VALUE_CHANGE,
	                                                       .addition = ActionAddition::ALLOWED});
}

void end_step() {
	actionLogger.closeAction(ActionType::PARAM_UNAUTOMATED_VALUE_CHANGE);
}

bool undo() {
	return actionLogger.revert(BEFORE, false, false);
}

bool redo() {
	return actionLogger.revert(AFTER, false, false);
}

/// The polarity @p clip's set gives the route, or none without the cable.
std::optional<uint8_t> route_polarity(Song& song, const Loaded& loaded, const Clip* clip) {
	const auto cables = deluge::edits::cables::list_at(song, {.owner = loaded.owner, .clip_id = clip->id()});
	const std::optional<std::size_t> index = deluge::edits::cables::index_in(cables, kSource, kResonance);
	return index ? std::optional{cables[*index].polarity} : std::nullopt;
}

CablePolarity other_than_default() {
	const auto fallback = static_cast<CablePolarity>(PatchCable::getDefaultPolarity(kSource));
	return fallback == CablePolarity::Bipolar ? CablePolarity::Unipolar : CablePolarity::Bipolar;
}

/// Make @p output's tracks linked (Track Link) or not, as a seed no step holds.
void link(Song& song, const Output& output, bool on = true) {
	const project::LaneWriteScope seed{project::LaneWrite::Fresh}; // the spec's seed
	song.project.output_structure.write(*output.id(), deluge::edits::sink<project::OutputRecords>(song.project))
	    ->track_link = on;
}

/// The route's baseline amount.
int32_t route_baseline(const Song& song, const Loaded& loaded) {
	return song.project.baselines.route(loaded.owner, deluge::bridge::cable_depth(kSource, kResonance)).amount;
}

/// Fill @p clip's set with cables of no route, to a voice's limit, as no step holds.
void fill(Song& song, const Loaded& loaded, const Clip* clip) {
	project::DocParamManager* set = song.project.backed_params.writable(
	    loaded.owner, clip->id(), deluge::edits::sink<project::BackedParamRecords>(song.project));
	for (uint32_t c = 0; set != nullptr && set->cables.size() < project::kMaxRoutesPerSet; c++) {
		set->cables.push_back({.depth = deluge::plugin::ParamId{0x7F000000u + c}, .polarity = 1});
	}
}

/// Two clips whose route the baseline holds at @p amount, each clip's cable at it, holding nothing of its own, linked.
Loaded two_cabled(int32_t amount) {
	Loaded loaded = open({lpf(0x20000000), lpf(0x20000000)});
	if (loaded.clips.size() != 2) {
		return loaded;
	}
	Song& song = *loaded.song;
	link(song, *loaded.synth);
	(void)turn(song, route_of(loaded, loaded.clips[0]), amount);
	end_step();
	link(song, *loaded.synth, false);
	for (const Clip* clip : loaded.clips) {
		(void)patch(song, loaded.owner, clip, kSource, kResonance, amount);
	}
	end_step();
	link(song, *loaded.synth);
	return loaded;
}

} // namespace

// clang-format off
describe lane_edit_records("Lane edits as records", ${
	context("a clip value", _ {
		it("holds a clip value turn as pairs alone", _ {
			Loaded loaded = fixture();
			expect(loaded.clips.size()).to_equal(std::size_t{1});
			if (loaded.clips.size() != 1) {
				return;
			}
			end_step();
			expect(turn(*loaded.song, lpf_of(loaded, loaded.clips[0]), 150)).to_equal(Error::NONE);
			end_step();
			expect(inverses_in(actionLogger.firstAction[BEFORE])).to_equal(std::size_t{0});
			spec::make_current(nullptr);
		});

		it("undoes a run of turns to the first value", _ {
			Loaded loaded = fixture();
			expect(loaded.clips.size()).to_equal(std::size_t{1});
			if (loaded.clips.size() != 1) {
				return;
			}
			Song& song = *loaded.song;
			const project::ParamAddress lpf = lpf_of(loaded, loaded.clips[0]);
			end_step();
			for (const int64_t value : {140, 160, 180}) {
				expect(turn(song, lpf, value)).to_equal(Error::NONE);
			}
			end_step();
			expect(undo()).to_be_true();
			expect(clip_value_of(song, lpf)).to_equal(std::optional<int64_t>{125});
			spec::make_current(nullptr);
		});

		it("takes out on undo a route a turn made", _ {
			Loaded loaded = open({lpf(0x20000000)});
			expect(loaded.clips.size()).to_equal(std::size_t{1});
			if (loaded.clips.size() != 1) {
				return;
			}
			Song& song = *loaded.song;
			Clip* clip = loaded.clips[0];
			end_step();
			expect(set(song, route_of(loaded, clip), k)).to_equal(Error::NONE);
			end_step();
			expect(undo()).to_be_true();
			expect(route_polarity(song, loaded, clip).has_value()).to_equal(false);
			expect(redo()).to_be_true();
			expect(route_polarity(song, loaded, clip))
			    .to_equal(std::optional<uint8_t>{static_cast<uint8_t>(PatchCable::getDefaultPolarity(kSource))});
			spec::make_current(nullptr);
		});

		it("gives back on undo a route a turn through zero took out, at its polarity", _ {
			Loaded loaded = open({lpf(0x20000000)});
			expect(loaded.clips.size()).to_equal(std::size_t{1});
			if (loaded.clips.size() != 1) {
				return;
			}
			Song& song = *loaded.song;
			Clip* clip = loaded.clips[0];
			const CablePolarity opposite = other_than_default();
			expect(patch(song, loaded.owner, clip, kSource, kResonance, k, opposite)).to_be_true();
			end_step();
			expect(set(song, route_of(loaded, clip), 0)).to_equal(Error::NONE);
			end_step();
			expect(route_polarity(song, loaded, clip).has_value()).to_equal(false);
			expect(undo()).to_be_true();
			expect(route_polarity(song, loaded, clip)).to_equal(std::optional<uint8_t>{static_cast<uint8_t>(opposite)});
			spec::make_current(nullptr);
		});

		it("takes out a route a run made with the other lane it turned", _ {
			Loaded loaded = fixture();
			expect(loaded.clips.size()).to_equal(std::size_t{1});
			if (loaded.clips.size() != 1) {
				return;
			}
			Song& song = *loaded.song;
			Clip* clip = loaded.clips[0];
			const project::ParamAddress lpf = lpf_of(loaded, clip);
			end_step();
			expect(set(song, route_of(loaded, clip), k)).to_equal(Error::NONE);
			expect(set(song, lpf, 170)).to_equal(Error::NONE);
			end_step();
			expect(undo()).to_be_true();
			expect(route_polarity(song, loaded, clip).has_value()).to_equal(false);
			expect(clip_value_of(song, lpf)).to_equal(std::optional<int64_t>{125});
			spec::make_current(nullptr);
		});

		it("keeps a tempo turn out of the history", _ {
			Loaded loaded = fixture();
			expect(loaded.clips.size()).to_equal(std::size_t{1});
			if (loaded.clips.size() != 1) {
				return;
			}
			Song& song = *loaded.song;
			const project::ParamAddress tempo{.owner = project::OwnerId::song(),
			                                  .space = project::ParamSpace::ENGINE,
			                                  .id = deluge::host::chains::param::kTempo};
			seed(song, tempo, 12000, {});
			end_step();
			expect(turn(song, lpf_of(loaded, loaded.clips[0]), 150)).to_equal(Error::NONE);
			end_step();
			const std::optional<uint32_t> newest = deluge::model::history().next_undo();
			expect(turn(song, tempo, 13000)).to_equal(Error::NONE);
			expect(clip_value_of(song, tempo)).to_equal(std::optional<int64_t>{13000});
			expect(deluge::model::history().next_undo()).to_equal(newest);
			expect(actionLogger.history_broken()).to_equal(false);
			expect(undo()).to_be_true();
			expect(clip_value_of(song, tempo)).to_equal(std::optional<int64_t>{13000});
			spec::make_current(nullptr);
		});
	});

	context("a Track Link turn", _ {
		it("holds a Track Link turn as pairs alone", _ {
			Loaded loaded = fixture();
			expect(loaded.clips.size()).to_equal(std::size_t{1});
			if (loaded.clips.size() != 1) {
				return;
			}
			link(*loaded.song, *loaded.synth);
			end_step();
			expect(turn(*loaded.song, lpf_of(loaded, loaded.clips[0]), 150)).to_equal(Error::NONE);
			end_step();
			expect(loaded.song->project.baselines.param(loaded.owner, ip::kLpfFrequency)).not_().to_equal(100);
			expect(inverses_in(actionLogger.firstAction[BEFORE])).to_equal(std::size_t{0});
			spec::make_current(nullptr);
		});

		it("gives back on undo the cables a route's clear took out", _ {
			Loaded loaded = two_cabled(30 * (1 << 24));
			expect(loaded.clips.size()).to_equal(std::size_t{2});
			if (loaded.clips.size() != 2) {
				return;
			}
			Song& song = *loaded.song;
			expect(turn(song, route_of(loaded, loaded.clips[0]), 0)).to_equal(Error::NONE);
			end_step();
			const auto listed = [&] {
				return std::pair{route_polarity(song, loaded, loaded.clips[0]).has_value(),
				                 route_polarity(song, loaded, loaded.clips[1]).has_value()};
			};
			expect(listed()).to_equal(std::pair{false, false});
			expect(undo()).to_be_true();
			expect(listed()).to_equal(std::pair{true, true});
			expect(redo()).to_be_true();
			expect(listed()).to_equal(std::pair{false, false});
			spec::make_current(nullptr);
		});

		it("refuses the undo of a clear whose cables no longer fit", _ {
			Loaded loaded = two_cabled(30 * (1 << 24));
			expect(loaded.clips.size()).to_equal(std::size_t{2});
			if (loaded.clips.size() != 2) {
				return;
			}
			Song& song = *loaded.song;
			expect(turn(song, route_of(loaded, loaded.clips[0]), 0)).to_equal(Error::NONE);
			end_step();
			fill(song, loaded, loaded.clips[0]);
			spec::PopupCapture popups;
			expect(undo()).to_be_false();
			expect(route_baseline(song, loaded)).to_equal(0);
			expect(popups.last(spec::PopupEvent::Kind::ERROR_CODE))
			    .to_equal(std::optional<std::string>{std::to_string(static_cast<int32_t>(Error::TooManyPatchCables))});
			spec::make_current(nullptr);
		});

		it("gives back a turn's values past a rebase that saturates", _ {
			Loaded loaded = open({lpf(0x30000000), lpf(0x20000000)});
			expect(loaded.clips.size()).to_equal(std::size_t{2});
			if (loaded.clips.size() != 2) {
				return;
			}
			Song& song = *loaded.song;
			constexpr int32_t kNearTop = std::numeric_limits<int32_t>::max() - 0x100;
			{
				const project::LaneWriteScope fresh{project::LaneWrite::Fresh}; // the spec's seed
				deluge::model::set_baseline(song, loaded.owner, ip::kLpfFrequency, kNearTop);
			}
			const auto values = [&] {
				return std::pair{value_of(song, loaded.owner, loaded.clips[0], ip::kLpfFrequency),
				                 value_of(song, loaded.owner, loaded.clips[1], ip::kLpfFrequency)};
			};
			const std::pair<int64_t, int64_t> before = values();
			link(song, *loaded.synth);
			end_step();
			expect(turn(song, lpf_of(loaded, loaded.clips[0]), int64_t{kNearTop} - 0x08000000)).to_equal(Error::NONE);
			end_step();
			const std::pair<int64_t, int64_t> turned = values();
			link(song, *loaded.synth, false);
			(void)save_preset(*loaded.synth, *loaded.clips[0], OutputType::SYNTH);
			const std::pair<int64_t, int64_t> saved = values();
			// The save moved the baseline past what the turn's undo can give back in an int32
			expect(int64_t{song.project.baselines.param(loaded.owner, ip::kLpfFrequency)} - turned.first + before.first)
			    .to_be_greater_than(int64_t{std::numeric_limits<int32_t>::max()});
			expect(undo()).to_be_true();
			expect(values()).to_equal(std::pair{before.first + (saved.first - turned.first),
			                                     before.second + (saved.second - turned.second)});
			spec::make_current(nullptr);
		});
	});
});
// clang-format on

CPPSPEC_SPEC(lane_edit_records)
