// Lane and param-set edits undo by their step's pairs alone: a clip value turn, a Track Link turn, a set's reset and
// an expression set made for a write keep no way back of their own.

#include "app/hosts.h"
#include "definitions_cxx.hpp"
#include "host/chains/params.h"
#include "model/action/action.h"
#include "model/action/action_logger.h"
#include "model/action/history.h"
#include "model/baselines.h"
#include "model/clip/clip.h"
#include "model/control_write.h"
#include "model/edits/cable_model.h"
#include "model/edits/commit.h"
#include "model/edits/edit.h"
#include "model/edits/expression_set.h"
#include "model/edits/reset_param_values.h"
#include "model/edits/reversible_edit.h"
#include "model/edits/set_clip_value.h"
#include "model/edits/set_param_value.h"
#include "model/edits/set_song_settings.h"
#include "model/edits/write_recorder.h"
#include "model/project_bridge/param_ids.h"
#include "model/project_bridge/param_stack.h"
#include "model/project_bridge/patch_cable_words.h"
#include "model/song/song.h"
#include "modulation/action/action_type.h"
#include "modulation/params/param.h"
#include "modulation/params/param_set.h"
#include "modulation/patch/patch_cable.h"
#include "plugin/types/param.h"
#include "ports/automation_facts.h"
#include "project/baselines.h"
#include "project/capture_stores.h"
#include "project/clip_address.h"
#include "project/edit_guard.h"
#include "project/lane_write_scope.h"
#include "project/owner_key.h"
#include "project/param_address.h"
#include "project/param_automation.h"
#include "project/param_node.h"
#include "project/song.h"
#include "project/while_recording.h"
#include "ui/scenes/bind/ports/automation_types.h"

#include "support/layered_songs.h"
#include "support/popup_capture.h"
#include "support/song_fixture.h"
#include "support/song_load.h"
#include "support/step_records.h"

#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <string>
#include <vector>

#include "ui/scenes/root_kinds.h"

#include "cppspec.hpp"
#include "support/spec_main.h"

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
	deluge::app::change_root(deluge::ui::scenes::root_kind::kSession); // undo opens steps only on a root view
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

/// How many cables @p clip's set lists.
std::size_t cable_count(const Song& song, const Loaded& loaded, const Clip* clip) {
	const project::DocParamManager* set = song.project.backed_params.find(loaded.owner, clip->id());
	return set != nullptr ? set->cables.size() : 0;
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

/// The set a menu's reset of @p clip edits.
project::OwnerKey set_of(const Loaded& loaded, const Clip* clip) {
	return {.owner = loaded.owner, .clip_id = clip->id()};
}

/// The menu's Reset Param Values of @p set.
Error reset(Song& song, const project::OwnerKey& set) {
	deluge::edits::Context ctx{song, song.project};
	return deluge::edits::reset_param_values(ctx, set);
}

/// The song's own volume lane.
project::ParamAddress song_volume() {
	return {.owner = project::OwnerId::song(),
	        .space = project::ParamSpace::ENGINE,
	        .id = deluge::bridge::paramIdOf(params::Kind::UnpatchedGlobal, params::UNPATCHED_VOLUME)};
}

/// Whether @p clip's own set holds CC @p cc in the model.
bool holds_cc(const Song& song, const Clip& clip, uint8_t cc) {
	const project::DocParamManager* set = song.project.clip_params.find(clip.id());
	return set != nullptr && std::ranges::contains(set->midi_params, cc, &project::DocMidiParam::cc);
}

/// A synth clip with no expression set, an undo step able to open, the history empty.
spec::SongFixture mpe_fixture() {
	spec::SongFixture f = spec::make_synth_song();
	spec::make_current(f.song);
	deluge::app::change_root(
	    deluge::ui::scenes::root_kind::kSession); // an undo step opens only with a view as the current UI
	actionLogger.deleteAllLogs();
	return f;
}

void end_mpe(const spec::SongFixture& /*f*/) {
	actionLogger.deleteAllLogs();
	deluge::app::take_down_uis();
	spec::make_current(nullptr);
}

/// The pitch-bend lane of @p f's clip, as the automation editor names it.
project::ParamAddress bend_of(const spec::SongFixture& f) {
	const deluge::ui::scenes::bind::LaneOwner owner =
	    deluge::ports::automation_facts().owner_of(project::ClipAddress{.clip_id = f.clip->id()}, false);
	return project::ParamAddress::of(owner.owner, {project::ParamSpace::EXPRESSION, deluge::plugin::ParamId{0}},
	                                 owner.clip_id);
}

/// The automation editor's write of @p value to @p address, over @p length ticks from the start (0: its value), into
/// the newest step as the editor's writes go.
Error write_bend(Song& song, const project::ParamAddress& address, int32_t value, int32_t length = 0) {
	deluge::edits::Context ctx{song, song.project};
	deluge::edits::SetParamValue edit{address, value,  project::WhileRecording::Record,
	                                  0,       length, deluge::edits::SetParamValue::Resolve::EXACT};
	return deluge::edits::apply(ctx, edit);
}

/// The newest step closed, so the next write opens one of its own.
void close_newest() {
	if (const Action* newest = actionLogger.firstAction[BEFORE]) {
		actionLogger.closeAction(newest->type);
	}
}

/// The bend ranges @p clip's expression set plays (main, then finger level); -1 each without a set.
std::pair<int32_t, int32_t> ranges_of(Clip& clip) {
	const ExpressionParamSet* set = clip.paramManager.getExpressionParamSet();
	return set != nullptr
	           ? std::pair<int32_t, int32_t>{set->bendRange(BEND_RANGE_MAIN), set->bendRange(BEND_RANGE_FINGER_LEVEL)}
			   : std::pair{-1, -1};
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
			expect(clip_value_of(song, route_of(loaded, clip))).to_equal(std::optional<int64_t>{k});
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
			expect(redo()).to_be_true();
			expect(route_polarity(song, loaded, clip).has_value()).to_equal(true);
			expect(clip_value_of(song, route_of(loaded, clip))).to_equal(std::optional<int64_t>{k});
			expect(clip_value_of(song, lpf)).to_equal(std::optional<int64_t>{170});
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

	context("a write no step holds", _ {
		it("keeps out of an open step a clip value written with no step", _ {
			Loaded loaded = fixture();
			expect(loaded.clips.size()).to_equal(std::size_t{1});
			if (loaded.clips.size() != 1) {
				return;
			}
			Song& song = *loaded.song;
			end_step();
			expect(set(song, lpf_of(loaded, loaded.clips[0]), 150)).to_equal(Error::NONE); // its step left open
			deluge::edits::Context ctx{song, song.project};
			deluge::edits::SetClipValue volume{song_volume(), 0x10000000};
			expect(deluge::edits::apply_unheld(ctx, volume)).to_equal(Error::NONE);
			const std::optional<int64_t> written = clip_value_of(song, song_volume());
			expect(actionLogger.history_broken()).to_equal(false);
			end_step();
			expect(undo()).to_be_true();
			expect(clip_value_of(song, lpf_of(loaded, loaded.clips[0]))).to_equal(std::optional<int64_t>{125});
			expect(clip_value_of(song, song_volume())).to_equal(written);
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
			expect(route_polarity(song, loaded, loaded.clips[0]).has_value()).to_equal(false);
			expect(route_polarity(song, loaded, loaded.clips[1]).has_value()).to_equal(false);
			expect(cable_count(song, loaded, loaded.clips[0])).to_equal(project::kMaxRoutesPerSet);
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
			expect(redo()).to_be_true();
			expect(values()).to_equal(saved);
			spec::make_current(nullptr);
		});
	});

	context("a Track Link turn of a CC", _ {
		it("undoes and redoes a linked turn of a MIDI track's CC", _ {
			Song* song = spec::load_song(spec::layered::fixture("MIDI_LAYERED.XML"));
			expect(song).not_().to_be_null();
			if (song == nullptr) {
				return;
			}
			spec::make_current(song);
			Output* midi = nullptr;
			for (Output* output = song->live.media.first_output; output != nullptr; output = output->next) {
				midi = output->type == OutputType::MIDI_OUT ? output : midi;
			}
			const std::vector<Clip*> clips = midi != nullptr ? clips_of(*song, midi) : std::vector<Clip*>{};
			expect(clips.empty()).to_be_false();
			if (clips.empty()) {
				spec::make_current(nullptr);
				return;
			}
			link(*song, *midi);
			deluge::app::change_root(deluge::ui::scenes::root_kind::kSession);
			actionLogger.deleteAllLogs();
			const project::OwnerId owner = project::OwnerId::instrument(*midi->id());
			const int32_t before = song->project.baselines.cc(owner, 74);
			const project::ParamAddress cc{.owner = project::OwnerId::clip(clips[0]->id()),
			                               .space = project::ParamSpace::MIDI_CC,
			                               .id = deluge::plugin::ParamId{74}};
			expect(turn(*song, cc, 0x20000000)).to_equal(Error::NONE);
			end_step();
			const int32_t turned = song->project.baselines.cc(owner, 74);
			expect(turned).not_().to_equal(before);
			expect(undo()).to_be_true();
			expect(song->project.baselines.cc(owner, 74)).to_equal(before);
			expect(redo()).to_be_true();
			expect(song->project.baselines.cc(owner, 74)).to_equal(turned);
			spec::make_current(nullptr);
		});
	});

	context("a set's reset", _ {
		it("holds a reset as pairs alone", _ {
			Loaded loaded = fixture();
			expect(loaded.clips.size()).to_equal(std::size_t{1});
			if (loaded.clips.size() != 1) {
				return;
			}
			actionLogger.deleteAllLogs();
			expect(reset(*loaded.song, set_of(loaded, loaded.clips[0]))).to_equal(Error::NONE);
			expect(inverses_in(actionLogger.firstAction[BEFORE])).to_equal(std::size_t{0});
			expect(undo()).to_be_true();
			expect(clip_value_of(*loaded.song, lpf_of(loaded, loaded.clips[0]))).to_equal(std::optional<int64_t>{125});
			spec::make_current(nullptr);
		});

		it("puts back the song set's lanes and tempo", _ {
			Loaded loaded = open({lpf(0x20000000)});
			Song& song = *loaded.song;
			expect(set(song, song_volume(), 0x10000000)).to_equal(Error::NONE);
			deluge::edits::set_tempo_bpm(song, 97.0F,
			                             {.type = ActionType::TEMPO_CHANGE, .addition = ActionAddition::NOT_ALLOWED});
			actionLogger.deleteAllLogs();
			const std::optional<int64_t> volume = clip_value_of(song, song_volume());
			const uint64_t tempo = song.project.settings.get()->samples_per_timer_tick_big;
			expect(reset(song, {.owner = project::OwnerId::song()})).to_equal(Error::NONE);
			expect(clip_value_of(song, song_volume())).not_().to_equal(volume);
			expect(undo()).to_be_true();
			expect(clip_value_of(song, song_volume())).to_equal(volume);
			expect(song.project.settings.get()->samples_per_timer_tick_big).to_equal(tempo);
			spec::make_current(nullptr);
		});

		it("gives back a cable the reset took out, with its depth", _ {
			Loaded loaded = fixture();
			expect(loaded.clips.size()).to_equal(std::size_t{1});
			if (loaded.clips.size() != 1) {
				return;
			}
			Song& song = *loaded.song;
			expect(patch(song, loaded.owner, loaded.clips[0], kSource, kResonance, 0x02000000)).to_be_true();
			end_step();
			actionLogger.deleteAllLogs();
			const std::optional<uint8_t> polarity = route_polarity(song, loaded, loaded.clips[0]);
			const std::optional<int64_t> depth = clip_value_of(song, route_of(loaded, loaded.clips[0]));
			expect(polarity.has_value()).to_be_true();
			expect(reset(song, set_of(loaded, loaded.clips[0]))).to_equal(Error::NONE);
			expect(route_polarity(song, loaded, loaded.clips[0])).to_equal(std::optional<uint8_t>{});
			expect(undo()).to_be_true();
			expect(route_polarity(song, loaded, loaded.clips[0])).to_equal(polarity);
			expect(clip_value_of(song, route_of(loaded, loaded.clips[0]))).to_equal(depth);
			expect(redo()).to_be_true();
			expect(route_polarity(song, loaded, loaded.clips[0])).to_equal(std::optional<uint8_t>{});
			spec::make_current(nullptr);
		});

		it("gives back a CC the reset took out, with its value", _ {
			spec::SongFixture f = spec::make_midi_song();
			spec::make_current(f.song);
			Song& song = *f.song;
			const project::ParamAddress cc{.owner = project::OwnerId::clip(f.clip->id()),
			                               .space = project::ParamSpace::MIDI_CC,
			                               .id = deluge::plugin::ParamId{74}};
			expect(set(song, cc, 0x10000000)).to_equal(Error::NONE);
			end_step();
			actionLogger.deleteAllLogs();
			const std::optional<int64_t> value = clip_value_of(song, cc);
			expect(value.has_value()).to_be_true();
			expect(reset(song, {.owner = project::OwnerId::clip(f.clip->id())})).to_equal(Error::NONE);
			expect(holds_cc(song, *f.clip, 74)).to_be_false();
			expect(undo()).to_be_true();
			expect(holds_cc(song, *f.clip, 74)).to_be_true();
			expect(clip_value_of(song, cc)).to_equal(value);
			spec::make_current(nullptr);
		});

		it("moves a reset's undo by a preset save between", _ {
			Loaded loaded = open({lpf(0x10000000), lpf(0x30000000)});
			expect(loaded.clips.size()).to_equal(std::size_t{2});
			if (loaded.clips.size() != 2) {
				return;
			}
			Song& song = *loaded.song;
			actionLogger.deleteAllLogs();
			expect(reset(song, set_of(loaded, loaded.clips[0]))).to_equal(Error::NONE);
			expect(actionLogger.firstAction[BEFORE]).not_().to_be_null();
			const int64_t reset_to = value_of(song, loaded.owner, loaded.clips[0], ip::kLpfFrequency);
			expect(set(song, lpf_of(loaded, loaded.clips[0]), reset_to + 0x08000000)).to_equal(Error::NONE);
			end_step();
			(void)save_preset(*loaded.synth, *loaded.clips[0], OutputType::SYNTH);
			expect(undo()).to_be_true();
			expect(value_of(song, loaded.owner, loaded.clips[0], ip::kLpfFrequency)).to_equal(reset_to);
			expect(undo()).to_be_true();
			expect(value_of(song, loaded.owner, loaded.clips[0], ip::kLpfFrequency)).to_equal(int64_t{0x10000000});
			spec::make_current(nullptr);
		});
	});

	context("an expression set made for a write", _ {
		it("holds a made set as pairs alone", _ {
			spec::SongFixture f = mpe_fixture();
			const project::ParamAddress bend = bend_of(f);
			expect(deluge::bridge::expression_set_missing(*f.song, bend)).to_be_true();
			expect(deluge::edits::make_expression_set(*f.song, bend)).to_be_true();
			expect(inverses_in(actionLogger.firstAction[BEFORE])).to_equal(std::size_t{0});
			end_mpe(f);
		});

		it("takes back with one undo the set a write made", _ {
			spec::SongFixture f = mpe_fixture();
			const project::ParamAddress bend = bend_of(f);
			expect(deluge::edits::make_expression_set(*f.song, bend)).to_be_true();
			expect(write_bend(*f.song, bend, 0x10000000)).to_equal(Error::NONE);
			close_newest();
			const std::optional<int64_t> written = clip_value_of(*f.song, bend);
			expect(written.has_value()).to_be_true();
			expect(undo()).to_be_true();
			expect(actionLogger.firstAction[BEFORE]).to_be_null();
			expect(deluge::bridge::expression_set_missing(*f.song, bend)).to_be_true();
			expect(redo()).to_be_true();
			expect(deluge::bridge::expression_set_missing(*f.song, bend)).to_be_false();
			expect(clip_value_of(*f.song, bend)).to_equal(written);
			end_mpe(f);
		});

		it("drops a made set only with its own step", _ {
			spec::SongFixture f = mpe_fixture();
			const project::ParamAddress bend = bend_of(f);
			expect(deluge::edits::make_expression_set(*f.song, bend)).to_be_true();
			expect(write_bend(*f.song, bend, 0x10000000)).to_equal(Error::NONE);
			close_newest();
			expect(actionLogger.getNewAction(ActionType::NOTE_EDIT, ActionAddition::NOT_ALLOWED)).not_().to_be_null();
			expect(write_bend(*f.song, bend, 0x20000000, 96)).to_equal(Error::NONE);
			close_newest();
			expect(deluge::bridge::automated_at(*f.song, bend)).to_be_true();
			expect(undo()).to_be_true();
			expect(deluge::bridge::expression_set_missing(*f.song, bend)).to_be_false();
			expect(undo()).to_be_true();
			expect(deluge::bridge::expression_set_missing(*f.song, bend)).to_be_true();
			end_mpe(f);
		});

		it("keeps the set's bend ranges after an undo and a redo", _ {
			spec::SongFixture f = mpe_fixture();
			const project::ParamAddress bend = bend_of(f);
			const std::optional<int32_t> clip_range = f.clip->fields().values.bend_range;
			expect(deluge::edits::make_expression_set(*f.song, bend)).to_be_true();
			close_newest();
			const std::pair<int32_t, int32_t> made = ranges_of(*f.clip);
			expect(undo()).to_be_true();
			expect(redo()).to_be_true();
			expect(ranges_of(*f.clip)).to_equal(made);
			expect(f.clip->fields().values.bend_range).to_equal(clip_range);
			end_mpe(f);
		});
	});
});
// clang-format on

DELUGE_SPEC(lane_edit_records_spec, lane_edit_records)
