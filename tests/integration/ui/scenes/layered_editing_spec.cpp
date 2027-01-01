// Layered editing (#5425): a control on an automated param edits its clip value, the curve moving with it, and the
// undo holds the clip value alone. Offsets are never clamped: a clip value past the range and back gives the curve
// back as it was.

#include "app/hosts.h"
#include "app/root_view.h"
#include "definitions_cxx.hpp"
#include "host/chains/params.h"
#include "model/action/action.h"
#include "model/action/action_logger.h"
#include "model/baselines.h"
#include "model/consequence/consequence.h"
#include "model/control_write.h"
#include "model/edits/cable_model.h"
#include "model/edits/edit.h"
#include "model/edits/reversible_edit.h"
#include "model/edits/set_cable_polarity.h"
#include "model/edits/set_clip_value.h"
#include "model/edits/set_param_value.h"
#include "model/edits/set_patch_cable.h"
#include "model/instrument/kit.h"
#include "model/model_stack.h"
#include "model/note/row_publication.h"
#include "model/project_bridge/lane_target.h"
#include "model/project_bridge/param_ids.h"
#include "model/project_bridge/param_stack.h"
#include "model/project_bridge/patch_cable_words.h"
#include "model/song/song.h"
#include "modulation/action/action_type.h"
#include "modulation/automation/lane_ops.h"
#include "modulation/automation/record_events.h"
#include "modulation/params/lane_publication.h"
#include "modulation/params/lane_snapshot.h"
#include "modulation/params/param.h"
#include "modulation/patch/patch_cable.h"
#include "playback/playback_handler.h"
#include "ports/automation_edits.h"
#include "ports/control_facts.h"
#include "ports/host_ports.h"
#include "ports/performance_params.h"
#include "ports/session_root.h"
#include "processing/players/played_set.h"
#include "processing/players/playing_value.h"
#include "processing/players/sound_player.h"
#include "processing/sound/sound_drum.h"
#include "processing/sound/sound_instrument.h"
#include "project/baselines.h"
#include "project/clip_address.h"
#include "project/edit_guard.h"
#include "project/instrument_slot.h"
#include "project/interpolation.h"
#include "project/lane_write_scope.h"
#include "project/param_address.h"
#include "project/param_automation.h"
#include "project/param_edit.h"
#include "project/param_layers.h"
#include "project/param_node.h"
#include "storage/document_format.h"
#include "support/lane_stacks.h"
#include "ui/controls/facts.h"
#include "ui/controls/learned.h"
#include "ui/controls/sink.h"
#include "ui/scenes/bind/ports/performance_params.h"
#include "ui/scenes/bind/ports/write_sink.h"
#include "ui/scenes/bind/target.h"
#include "ui/scenes/performance/performance_scene.h"

#include "support/layered_songs.h"
#include "support/song_fixture.h"
#include "support/song_load.h"
#include "support/step_records.h"
#include "support/value_records.h"

#include "definitions_cxx.hpp"
#include "instruments/classic/cables.h"
#include "model/edits/edit.h"
#include "model/edits/reversible_edit.h"
#include "model/edits/write_recorder.h"
#include "modulation/action/action_type.h"
#include "plugin/types/param.h"
#include "project/capture_stores.h"
#include "project/clip_address.h"
#include "project/edit_guard.h"
#include "project/instrument_slot.h"
#include "project/interpolation.h"
#include "project/param_layers.h"
#include "project/record_store.h"
#include "project/setting_group.h"
#include "project/while_recording.h"
#include "ui/scenes/bind/ports/automation_edits.h"
#include "ui/scenes/bind/ports/ports.h"
#include <cstddef>
#include <cstdint>
#include <expected>
#include <functional>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

#include "ui/scenes/root_kinds.h"

#include "cppspec.hpp"

import deluge.instruments.classic.params;
import deluge.instruments.classic.patch;

using namespace deluge::ui::scenes;
using namespace deluge::ui::scenes::spec::layered;
using deluge::ui::scenes::spec::inverses_in;
namespace project = deluge::project;
namespace ip = deluge::instruments::classic::params;
namespace params = deluge::modulation::params;
using deluge::instruments::classic::patch::CablePolarity;
using deluge::instruments::classic::patch::CableTarget;
using deluge::ui::controls::Resolution;

namespace {

constexpr int32_t k = 1 << 28;
/// #5425's parameter_control_value fixture loops over 32 ticks.
constexpr int32_t kLoop = 32;
/// The route the specs patch: envelope 1 to the filter's resonance.
constexpr PatchSource kSource = PatchSource::Envelope1;
const CableTarget kResonance = CableTarget::param(params::LOCAL_LPF_RESONANCE);

/// One node to seed: its position, its offset from the clip value, and whether it ramps from the one before.
struct Node {
	int32_t pos;
	int64_t offset;
	bool ramp = false;
};

/// @p clips loaded on the session view: undo opens steps only on a root view.
Loaded open(const std::vector<std::string>& clips) {
	Loaded loaded = load(clips);
	deluge::app::change_root(deluge::ui::scenes::root_kind::kSession);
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

/// The cable list's address of @p clip's set.
project::ParamAddress set_of(const Loaded& loaded, const Clip* clip) {
	return {.owner = loaded.owner, .clip_id = clip->id()};
}

/// Give @p address's lane the clip value @p clip_value and @p nodes, as a file would hold them.
void seed(Song& song, const project::ParamAddress& address, int64_t clip_value, const std::vector<Node>& nodes) {
	const project::EditGuard guard{project::ModelEdit::ParamStore};
	const deluge::project::LaneWriteScope scope{deluge::project::LaneWrite::Load}; // the song's seed: no step holds it
	project::DocAutoParam* lane = song.project.resolve_param(address, deluge::edits::recorder());
	if (lane == nullptr) {
		return;
	}
	project::set_clip_value(*lane, project::baseline_for(song.project, address), clip_value);
	lane->write_nodes().clear();
	for (const Node& node : nodes) {
		const auto at = lane->write_nodes().insertSorted(node.pos);
		if (!at) {
			return;
		}
		project::RelativeParamNode& made = lane->write_nodes()[*at];
		made.set_offset(node.offset);
		made.set_interpolated(node.ramp);
	}
}

const project::DocAutoParam* lane_at(Song& song, const project::ParamAddress& address) {
	return song.project.resolve_param(address, deluge::edits::recorder());
}

std::optional<int64_t> clip_value_of(Song& song, const project::ParamAddress& address) {
	const project::DocAutoParam* lane = lane_at(song, address);
	return lane != nullptr ? std::optional{project::clip_value(project::baseline_for(song.project, address), *lane)}
	                       : std::nullopt;
}

std::vector<int64_t> offsets_of(Song& song, const project::ParamAddress& address) {
	std::vector<int64_t> out;
	if (const project::DocAutoParam* lane = lane_at(song, address)) {
		for (const project::RelativeParamNode& node : lane->nodes()) {
			out.push_back(node.offset());
		}
	}
	return out;
}

int32_t value_at(Song& song, const project::ParamAddress& address, uint32_t pos) {
	const project::DocAutoParam* lane = lane_at(song, address);
	return lane != nullptr
	           ? project::getValueAtPos({.baseline = project::baseline_for(song.project, address)}, *lane, pos, kLoop)
			   : 0;
}

/// Apply SetClipValue as a control's write does: in the parameter-change step, joining an open one.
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

/// The newest undo step's records: how many, and how many snapshot a whole lane.
std::pair<std::size_t, std::size_t> records_of_newest_step() {
	std::size_t all = 0;
	std::size_t snapshots = 0;
	if (const Action* step = actionLogger.firstAction[BEFORE]) {
		for (const Consequence* c = step->firstConsequence; c != nullptr; c = c->next) {
			all++;
			snapshots +=
			    c->type == Consequence::CONSEQUENCE_EDIT
			            && static_cast<const ConsequenceEdit*>(c)->merge_key() == deluge::edits::MergeKey::RECORD_PAIRS
			        ? spec::value_record_count(*c)
					: 0;
		}
	}
	return {all, snapshots};
}

/// The newest step's records that hold an edit's own way back (none where its pairs alone undo it), and the lanes its
/// pairs hold.
std::pair<std::size_t, std::size_t> pairs_of_newest_step() {
	return {inverses_in(actionLogger.firstAction[BEFORE]), records_of_newest_step().second};
}

/// The polarity @p clip's set gives the route, or none without the cable.
std::optional<uint8_t> route_polarity(Song& song, const Loaded& loaded, const Clip* clip) {
	const auto cables = deluge::edits::cables::list_at(song, set_of(loaded, clip));
	const std::optional<std::size_t> index = deluge::edits::cables::index_in(cables, kSource, kResonance);
	return index ? std::optional{cables[*index].polarity} : std::nullopt;
}

/// A synth clip whose filter is the #5425 fixture's: baseline 100, clip value 125, nodes 135 at 0 and 155 (a ramp) at
/// 16 — offsets 10 and 30.
Loaded fixture() {
	Loaded loaded = open({lpf(0x20000000)});
	if (loaded.clips.size() == 1) {
		{
			const deluge::project::LaneWriteScope seed{deluge::project::LaneWrite::Fresh}; // the spec's seed
			deluge::model::set_baseline(*loaded.song, loaded.owner, ip::kLpfFrequency, 100);
		}
		seed(*loaded.song, lpf_of(loaded, loaded.clips[0]), 125, {{0, 10}, {16, 30, true}});
	}
	return loaded;
}

const deluge::ui::controls::Facts& facts() {
	return deluge::ports::control_facts();
}

/// A gold knob's (or, with @p resolution, a learned knob's) turn of @p address to @p value, through the app's sink.
bool turn(const project::ParamAddress& address, int32_t value, Resolution resolution = Resolution::Knob,
          int32_t pos = 0, int32_t length = 0) {
	return deluge::ports::host_ports().controls_sink->write_param(address, value, pos, length, resolution);
}

/// The synth's filter menu set to @p value on @p clip.
bool menu_write(const Loaded& loaded, const Clip* clip, int32_t value) {
	const bind::Addresses where{.slot = project::SlotAddress{project::SlotAddress::Kind::OUTPUT, *loaded.synth->id()},
	                            .clip = project::ClipAddress{clip->id()}};
	return deluge::ports::host_ports().writes->write(
	    {.target = {.kind = bind::Target::Kind::PARAM, .param = ip::kLpfFrequency},
		 .where = where,
		 .param_value = value});
}

/// The route's cable menu set to @p value on @p clip.
bool cable_menu(const Loaded& loaded, const Clip* clip, int32_t value) {
	const bind::Addresses where{.slot = project::SlotAddress{project::SlotAddress::Kind::OUTPUT, *loaded.synth->id()},
	                            .clip = project::ClipAddress{clip->id()}};
	return deluge::ports::host_ports().writes->write(
	    {.target = {.kind = bind::Target::Kind::CABLE, .param = route_of(loaded, clip).id},
		 .where = where,
		 .param_value = value,
		 .polarity = deluge::instruments::classic::Polarity::Bipolar});
}

void link(Song& song, const Output& output, bool on = true) {
	{
		const deluge::project::LaneWriteScope seed{deluge::project::LaneWrite::Fresh}; // the spec's seed
		song.project.output_structure
		    .write(*output.id(), deluge::edits::sink<deluge::project::OutputRecords>(song.project))
		    ->track_link = on;
	}
}

/// Whether the lane's player holds an override (a knob's value over the automation it plays).
bool overridden(Song& song, const project::ParamAddress& address) {
	return deluge::players::playingOverride(song, address).value_or(false);
}

/// The newest undo step's records of an edit (a ReversibleEdit's inverse).
std::size_t edit_records_of_newest_step() {
	std::size_t edits = 0;
	if (const Action* step = actionLogger.firstAction[BEFORE]) {
		for (const Consequence* c = step->firstConsequence; c != nullptr; c = c->next) {
			edits += c->type == Consequence::CONSEQUENCE_EDIT ? 1 : 0;
		}
	}
	return edits;
}

/// The lane's player takes its value at @p pos, as a playhead's move makes it (#5425's grabValueFromPos): the spec's
/// transport plays no ticks.
void grab(Song& song, const project::ParamAddress& address, uint32_t pos) {
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	ModelStackWithAutoParam* stack = deluge::test::param_stack_exact(song, address, memory);
	if (stack != nullptr && stack->autoParam != nullptr) {
		stack->autoParam->grabValueFromPos(pos, stack, deluge::players::shownValue(*stack));
	}
}

/// Saves and restores the transport a case changes.
struct Transport {
	uint8_t state = playbackHandler.playbackState;
	RecordingMode recording = playbackHandler.recording;
	~Transport() {
		playbackHandler.playbackState = state;
		playbackHandler.recording = recording;
	}
	static void play() { playbackHandler.playbackState = PLAYBACK_SWITCHED_ON | PLAYBACK_CLOCK_INTERNAL_ACTIVE; }
	static void stop() { playbackHandler.playbackState = 0; }
	/// Play with @p clip armed and recording.
	static void record(Clip& clip) {
		clip.armedForRecording = true;
		clip.activeIfNoSolo = true;
		play();
		playbackHandler.recording = RecordingMode::NORMAL;
	}
};

} // namespace

// clang-format off
describe layered_editing("Layered editing", ${
	context("deleting automation", _ {
		// #5425's ParameterControlValueTests' tail: a delete clears the curve and reveals the clip value under it,
		// whichever way it comes; the fixture's clip value is 125 under nodes 135 and 155
		const auto revealed = [](const std::function<void(Loaded&, const project::ParamAddress&)>& clear) {
			Loaded loaded = fixture();
			if (loaded.clips.size() != 1) {
				return std::tuple{std::optional<int64_t>{}, std::size_t{99}, std::optional<int32_t>{}, int32_t{}};
			}
			Clip& clip = *loaded.clips[0];
			const project::ParamAddress lpf = lpf_of(loaded, &clip);
			// The synth's player plays the curve's first node, then what the delete leaves
			alignas(ModelStackWithTimelineCounter) char memory[MODEL_STACK_MAX_SIZE];
			(void)loaded.synth->setActiveClip(setupModelStackWithTimelineCounter(memory, loaded.song, &clip),
			                                  PgmChangeSend::NEVER);
			loaded.synth->bindPlayer();
			grab(*loaded.song, lpf, 0);
			clear(loaded, lpf);
			// The job's end and the next render's take of its batch, which the player follows
			deluge::modulation::publishDirtyLanes(true);
			loaded.song->live.rows.settle(*loaded.song);
			loaded.synth->player().follow(deluge::players::Position{.pos = 0, .length = kLoop});
			auto out = std::tuple{clip_value_of(*loaded.song, lpf), offsets_of(*loaded.song, lpf).size(),
			                      deluge::model::control_value(*loaded.song, lpf, {}),
			                      loaded.synth->player().patched(params::LOCAL_LPF_FREQ)};
			loaded.synth->player().unbind();
			spec::make_current(nullptr);
			return out;
		};
		const auto kRevealed =
		    std::tuple{std::optional<int64_t>{125}, std::size_t{0}, std::optional<int32_t>{125}, int32_t{125}};

		it("reveals the clip value through the menu's delete (shift+select)", _ {
			expect(revealed([](Loaded&, const project::ParamAddress& lpf) {
				(void)deluge::ports::host_ports().writes->delete_automation(lpf);
			})).to_equal(kRevealed);
		});

		it("reveals the clip value through a gold knob's delete (shift+push)", _ {
			expect(revealed([](Loaded&, const project::ParamAddress& lpf) {
				(void)deluge::ports::host_ports().controls_sink->delete_knob_automation(lpf);
			})).to_equal(kRevealed);
		});

		it("reveals the clip value through the automation editor's clear", _ {
			expect(revealed([](Loaded&, const project::ParamAddress& lpf) {
				deluge::ports::automation_edits().clear(lpf);
			})).to_equal(kRevealed);
		});

		it("reveals the clip value through clearing all of a clip's automation", _ {
			expect(revealed([](Loaded& loaded, const project::ParamAddress& lpf) {
				// The seeded nodes flagged as a write's notify flags them: clearing all walks the flagged lanes
				if (const std::optional<deluge::bridge::LaneTarget> lane = deluge::bridge::lane_exact(*loaded.song, lpf)) {
					lane->collection->notifyParamModifiedInSomeWay(
					    *lane, {.automation_changed = true, .automated_before = false, .automated_now = true});
				}
				deluge::ports::automation_edits().clear_all(
				    {.owner = loaded.owner, .clip_id = loaded.clips[0]->id()});
			})).to_equal(kRevealed);
		});

		// The engine's own region write (for a lane the model's tree does not resolve) follows the kernel's rule: a stopped
	// write leaves the clip value under the curve it makes
	it("the engine's stopped region write leaves the clip value", _ {
		expect(revealed([&](Loaded& loaded, const project::ParamAddress& lpf) {
			const std::optional<deluge::bridge::LaneTarget> lane = deluge::bridge::lane_exact(*loaded.song, lpf);
			expect(lane.has_value()).to_be_true();
			if (!lane) {
				return;
			}
			{
				const deluge::project::LaneWriteScope scope{deluge::project::LaneWrite::Load}; // the song's seed: no step holds it
				deluge::automation::set_value_for_region(*lane, 8, 4, 140, project::Interpolation::step());
			}
			expect(clip_value_of(*loaded.song, lpf)).to_equal(std::optional<int64_t>{125});
			(void)deluge::ports::host_ports().writes->delete_automation(lpf);
		})).to_equal(kRevealed);
	});

	it("AStoppedRegionWriteLeavesTheClipValueADeleteReveals", _ {
			// #5425's setValueForRegion: stopped, the written value plays as the curve's (setCurrentValueBasicForSetup
			// on an automated lane), the clip value under it kept
			expect(revealed([&](Loaded& loaded, const project::ParamAddress& lpf) {
				deluge::edits::Context ctx{*loaded.song, loaded.song->project};
				deluge::edits::SetParamValue edit{lpf,
				                                  140,
				                                  deluge::project::WhileRecording::Record, 8,
				                                  4,
				                                  deluge::edits::SetParamValue::Resolve::EXACT,
				                                  true,
				                                  deluge::edits::SetParamValue::Write::USER,
				                                  project::Interpolation::step()};
				expect(deluge::edits::apply(ctx, edit)).to_equal(Error::NONE);
				expect(std::pair{clip_value_of(*loaded.song, lpf), deluge::model::control_value(*loaded.song, lpf, {})})
				    .to_equal(std::pair{std::optional<int64_t>{125}, std::optional<int32_t>{125}});
				(void)deluge::ports::host_ports().writes->delete_automation(lpf);
			})).to_equal(kRevealed);
		});

		it("undoing a delete brings the curve back over the same clip value", _ {
			Loaded loaded = fixture();
			expect(loaded.clips.size()).to_equal(std::size_t{1});
			if (loaded.clips.size() != 1) {
				return;
			}
			Song& song = *loaded.song;
			const project::ParamAddress lpf = lpf_of(loaded, loaded.clips[0]);
			expect(deluge::ports::host_ports().writes->delete_automation(lpf)).to_equal(true);
			expect(undo()).to_equal(true);
			expect(std::pair{clip_value_of(song, lpf), offsets_of(song, lpf)})
			    .to_equal(std::pair{std::optional<int64_t>{125}, std::vector<int64_t>{10, 30}});
			spec::make_current(nullptr);
		});

		it("plays an undone delete from its job's batch, with no lane install in the render's reach", _ {
			Loaded loaded = fixture();
			expect(loaded.clips.size()).to_equal(std::size_t{1});
			if (loaded.clips.size() != 1) {
				return;
			}
			Song& song = *loaded.song;
			Clip& clip = *loaded.clips[0];
			const project::ParamAddress lpf = lpf_of(loaded, &clip);
			alignas(ModelStackWithTimelineCounter) char memory[MODEL_STACK_MAX_SIZE];
			(void)loaded.synth->setActiveClip(setupModelStackWithTimelineCounter(memory, loaded.song, &clip),
			                                  PgmChangeSend::NEVER);
			loaded.synth->bindPlayer();
			const auto job_end = [&] {
				deluge::modulation::publishDirtyLanes(true);
				song.live.rows.settle(song); // and the render's take of its batch
			};
			job_end();
			const uint32_t in_reach = deluge::modulation::directInstallsInReach();
			expect(deluge::ports::host_ports().writes->delete_automation(lpf)).to_equal(true);
			job_end();
			expect(undo()).to_equal(true);
			job_end();
			loaded.synth->player().follow(deluge::players::Position{.pos = 0, .length = kLoop});
			expect(std::tuple{deluge::modulation::directInstallsInReach() - in_reach,
			                  deluge::modulation::checkPublished(song),
			                  loaded.synth->player().patched(params::LOCAL_LPF_FREQ)})
			    .to_equal(std::tuple{uint32_t{0}, 0, int32_t{135}});
			loaded.synth->player().unbind();
			spec::make_current(nullptr);
		});
	});

	context("#5425's region and editor rows", _ {
		// track_link_tests.cpp and instrument_input_tests.cpp, unlinked; k = 2^28, the route envelope 1 to the
		// filter's resonance, the other route velocity to it
		constexpr int32_t kStrength = 1 << 28;
		const auto other_of = [](const Loaded& loaded, const Clip* clip) {
			return project::ParamAddress{.owner = loaded.owner,
			                             .space = project::ParamSpace::ENGINE,
			                             .id = deluge::bridge::cable_depth(PatchSource::Velocity, kResonance),
			                             .clip_id = clip->id()};
		};
		const auto make_route = [](Song& song, const project::ParamAddress& address, int32_t strength) {
			deluge::edits::Context ctx{song, song.project};
			deluge::edits::SetPatchCable edit{address, strength, deluge::instruments::classic::Polarity::Bipolar, deluge::project::WhileRecording::Record};
			return deluge::edits::apply(ctx, edit);
		};
		// A write of @p value over the whole of @p clip's loop, as the automation editor's region write makes it
		const auto write_loop = [](Song& song, const project::ParamAddress& address, const Clip* clip, int32_t value) {
			deluge::edits::Context ctx{song, song.project};
			deluge::edits::SetParamValue edit{address,
			                                  value,
			                                  deluge::project::WhileRecording::Record, 0,
			                                  clip->loopLength(),
			                                  deluge::edits::SetParamValue::Resolve::EXACT,
			                                  true,
			                                  deluge::edits::SetParamValue::Write::USER,
			                                  project::Interpolation::step()};
			return deluge::edits::apply(ctx, edit);
		};

		it("AFullLoopEditOfAnAutomatedRouteLeavesOtherRoutes", _ {
			Loaded loaded = open({lpf(0x20000000)});
			expect(loaded.clips.size()).to_equal(std::size_t{1});
			if (loaded.clips.size() != 1) {
				return;
			}
			Song& song = *loaded.song;
			const Clip* clip = loaded.clips[0];
			const project::ParamAddress route = route_of(loaded, clip);
			const project::ParamAddress other = other_of(loaded, clip);
			expect(make_route(song, route, kStrength)).to_equal(Error::NONE);
			expect(make_route(song, other, kStrength)).to_equal(Error::NONE);
			seed(song, route, 0, {{.pos = 0, .offset = kStrength}, {.pos = 6, .offset = kStrength * 2}});
			expect(write_loop(song, route, clip, kStrength / 2)).to_equal(Error::NONE);
			expect(std::pair{clip_value_of(song, route), clip_value_of(song, other)})
			    .to_equal(std::pair{std::optional<int64_t>{kStrength / 2}, std::optional<int64_t>{kStrength}});
			spec::make_current(nullptr);
		});

		it("WritingZeroOverTheWholeLoopReportsTheRouteGone", _ {
			Loaded loaded = open({lpf(0x20000000)});
			expect(loaded.clips.size()).to_equal(std::size_t{1});
			if (loaded.clips.size() != 1) {
				return;
			}
			Song& song = *loaded.song;
			const Clip* clip = loaded.clips[0];
			const project::ParamAddress other = other_of(loaded, clip);
			expect(make_route(song, route_of(loaded, clip), kStrength)).to_equal(Error::NONE);
			expect(make_route(song, other, kStrength)).to_equal(Error::NONE);
			expect(write_loop(song, route_of(loaded, clip), clip, 0)).to_equal(Error::NONE);
			expect(std::pair{route_polarity(song, loaded, clip), clip_value_of(song, other)})
			    .to_equal(std::pair{std::optional<uint8_t>{}, std::optional<int64_t>{kStrength}});
			spec::make_current(nullptr);
		});

		it("ALearnedKnobsRegionWriteStepsWhileTheAutomationEditorIsShown", _ {
			// A region write ramps only where its caller asks: a learned knob's, over a held region, steps
			Loaded loaded = open({lpf(0x20000000)});
			expect(loaded.clips.size()).to_equal(std::size_t{1});
			if (loaded.clips.size() != 1) {
				return;
			}
			Song& song = *loaded.song;
			const project::ParamAddress filter = lpf_of(loaded, loaded.clips[0]);
			seed(song, filter, 0x20000000, {{.pos = 0, .offset = 0}, {.pos = 72, .offset = 0}});
			(void)deluge::model::control_write(
			    song, {.address = filter, .value = 0x60000000, .source = deluge::model::ControlSource::Learned},
			    {.region_length = 24, .region_pos = 24}, deluge::project::WhileRecording::Record);
			const int32_t region = value_at(song, filter, 24);
			expect(region).not_().to_equal(value_at(song, filter, 0));
			expect(std::pair{value_at(song, filter, 12), value_at(song, filter, 30)})
			    .to_equal(std::pair{value_at(song, filter, 0), region});
			spec::make_current(nullptr);
		});

		it("PerformanceViewsSelectEncoderStepsAnAutomatedEffectOnEachDetent", _ {
			// The song's automated pan, stopped: each detent turns on from the value playing, its automation left
			Loaded loaded = open({lpf(0x20000000)});
			Song& song = *loaded.song;
			const deluge::plugin::ParamId pan_id =
			    deluge::bridge::paramIdOf(params::Kind::UnpatchedGlobal, params::UNPATCHED_PAN);
			const project::ParamAddress pan{
			    .owner = project::OwnerId::song(), .space = project::ParamSpace::ENGINE, .id = pan_id};
			seed(song, pan, 0, {{.pos = 0, .offset = 0}});
			if (const std::optional<deluge::bridge::LaneTarget> lane = deluge::bridge::lane_exact(song, pan)) {
				lane->collection->notifyParamModifiedInSomeWay(
				    *lane, {.automation_changed = true, .automated_before = false, .automated_now = true});
			}
			deluge::app::seat_root(deluge::ui::scenes::root_kind::kPerformance); // the knobs on the song
			(void)deluge::app::open_root_view(deluge::ui::scenes::root_kind::kPerformance);
			deluge::ui::scenes::bind::PerformanceParams& perf = deluge::ports::performance_params();
			const std::optional<int32_t> start = perf.knob_pos(pan_id);
			expect(start).to_equal(std::optional<int32_t>{0});
			std::vector<std::optional<int32_t>> turned;
			for (int detent = 0; detent < 2; ++detent) {
				const std::optional<int32_t> now = perf.knob_pos(pan_id);
				expect(perf.set_knob_pos(pan_id, now.value_or(0) + 1)).to_equal(true);
				turned.push_back(perf.knob_pos(pan_id));
			}
			expect(std::pair{turned, offsets_of(song, pan).size()})
			    .to_equal(std::pair{std::vector<std::optional<int32_t>>{1, 2}, std::size_t{1}});
			deluge::app::take_down_uis();
			spec::make_current(nullptr);
		});

		it("RedoingALearnedKnobsNewRouteRestoresItsPolarity", _ {
			// Our polarity switch is a step of its own (cable_edits_spec): two undos take back it and the route, two
			// redos bring the route back with the polarity chosen
			Loaded loaded = open({lpf(0x20000000)});
			expect(loaded.clips.size()).to_equal(std::size_t{1});
			if (loaded.clips.size() != 1) {
				return;
			}
			Song& song = *loaded.song;
			const Clip* clip = loaded.clips[0];
			const project::ParamAddress route = route_of(loaded, clip);
			expect(route_polarity(song, loaded, clip).has_value()).to_be_false();
			(void)deluge::model::control_write(
			    song, {.address = route, .value = kStrength, .source = deluge::model::ControlSource::Learned}, {}, deluge::project::WhileRecording::Record);
			end_step();
			const std::optional<uint8_t> created = route_polarity(song, loaded, clip);
			expect(created.has_value()).to_be_true();
			if (!created) {
				spec::make_current(nullptr);
				return;
			}
			const auto chosen = *created == 1 ? deluge::instruments::classic::Polarity::Unipolar
			                                  : deluge::instruments::classic::Polarity::Bipolar;
			{
				deluge::edits::Context ctx{song, song.project};
				deluge::edits::SetCablePolarity flip{route, chosen};
				expect(deluge::edits::apply(ctx, flip)).to_equal(Error::NONE);
			}
			end_step();
			expect(undo()).to_equal(true);
			expect(undo()).to_equal(true);
			const bool undone = !route_polarity(song, loaded, clip).has_value();
			expect(redo()).to_equal(true);
			expect(redo()).to_equal(true);
			expect(std::pair{undone, route_polarity(song, loaded, clip)})
			    .to_equal(std::pair{true, std::optional<uint8_t>{static_cast<uint8_t>(chosen)}});
			spec::make_current(nullptr);
		});
	});

	context("MIDI Follow over automation", _ {
		// #5425's TrackLinkTests' filter: nodes k at 0 and 3k at 16 (a ramp) over the clip value 2k, playing at 16
		const auto followed = [] {
			Loaded loaded = open({lpf(0x20000000)});
			if (loaded.clips.size() == 1) {
				seed(*loaded.song, lpf_of(loaded, loaded.clips[0]), 2 * int64_t{k}, {{0, -k}, {16, k, true}});
				loaded.clips[0]->lastProcessedPos = 16;
				loaded.clips[0]->activeIfNoSolo = true;
			}
			return loaded;
		};

		it("AFollowingControllerMovesTheCurveByItsOwnMovement", _ {
			Loaded loaded = followed();
			expect(loaded.clips.size()).to_equal(std::size_t{1});
			if (loaded.clips.size() != 1) {
				return;
			}
			Song& song = *loaded.song;
			const project::ParamAddress lpf = lpf_of(loaded, loaded.clips[0]);
			{
				const Transport saved;
				Transport::play();
				expect(turn(lpf, (3 * k) + (k / 2), Resolution::Follow)).to_equal(true);
				expect(std::pair{value_at(song, lpf, 16), value_at(song, lpf, 0)})
				    .to_equal(std::pair{(3 * k) + (k / 2), k + (k / 2)});
			}
			expect(std::pair{deluge::model::control_value(song, lpf, {}), offsets_of(song, lpf).size()})
			    .to_equal(std::pair{std::optional<int32_t>{(2 * k) + (k / 2)}, std::size_t{2}});
			spec::make_current(nullptr);
		});

		it("AFollowingControllerSettingTheSameValueAgainChangesNothing", _ {
			Loaded loaded = open({lpf(0x20000000)});
			expect(loaded.clips.size()).to_equal(std::size_t{1});
			if (loaded.clips.size() != 1) {
				return;
			}
			Song& song = *loaded.song;
			Clip& clip = *loaded.clips[0];
			const project::ParamAddress lpf = lpf_of(loaded, &clip);
			// A node at the top set over the clip value k, the clip value raised to 2k since: the curve pushed past
			seed(song, lpf, 2 * int64_t{k}, {{0, int64_t{INT32_MAX} - k}});
			clip.activeIfNoSolo = true;
			const int32_t target = k / 4;
			const Transport saved;
			Transport::play();
			expect(turn(lpf, target, Resolution::Follow)).to_equal(true);
			grab(song, lpf, 0);
			const std::optional<int64_t> first = clip_value_of(song, lpf);
			const std::optional<int32_t> reported =
			    deluge::model::control_value(song, lpf, {.follows_playing = true});
			expect(turn(lpf, target, Resolution::Follow)).to_equal(true);
			expect(std::pair{clip_value_of(song, lpf), value_at(song, lpf, 0)})
			    .to_equal(std::pair{first, target});
			expect(reported).to_equal(std::optional{target});
			spec::make_current(nullptr);
		});

		it("a learned knob's pickup compares against the clip value", _ {
			Loaded loaded = followed();
			expect(loaded.clips.size()).to_equal(std::size_t{1});
			if (loaded.clips.size() != 1) {
				return;
			}
			const project::ParamAddress lpf = lpf_of(loaded, loaded.clips[0]);
			grab(*loaded.song, lpf, 16);
			const Transport saved;
			Transport::play();
			expect(std::pair{deluge::ui::controls::value_for_move(facts(), lpf, std::nullopt),
			                 deluge::ui::controls::value_for_move(facts(), lpf, std::nullopt, true)})
			    .to_equal(std::pair{std::optional<int32_t>{2 * k}, std::optional<int32_t>{3 * k}});
			spec::make_current(nullptr);
		});
	});

	context("#5425's clip value tests", _ {
		it("ClipEditPreservesCurve", _ {
			Loaded loaded = fixture();
			expect(loaded.clips.size()).to_equal(std::size_t{1});
			if (loaded.clips.size() != 1) {
				return;
			}
			Song& song = *loaded.song;
			const project::ParamAddress lpf = lpf_of(loaded, loaded.clips[0]);
			expect(value_at(song, lpf, 8)).to_equal(145);
			expect(set(song, lpf, 150)).to_equal(Error::NONE);
			expect(std::pair{clip_value_of(song, lpf), value_at(song, lpf, 8)})
			    .to_equal(std::pair{std::optional<int64_t>{150}, 170});
			expect(std::pair{offsets_of(song, lpf), song.project.baselines.param(loaded.owner, ip::kLpfFrequency)})
			    .to_equal(std::pair{std::vector<int64_t>{10, 30}, 100});
			end_step();
			spec::make_current(nullptr);
		});

		it("ClipEditRetainsUnclampedCurveOvershoot", _ {
			Loaded loaded = fixture();
			expect(loaded.clips.size()).to_equal(std::size_t{1});
			if (loaded.clips.size() != 1) {
				return;
			}
			Song& song = *loaded.song;
			const project::ParamAddress lpf = lpf_of(loaded, loaded.clips[0]);
			expect(set(song, lpf, std::numeric_limits<int32_t>::max())).to_equal(Error::NONE);
			expect(std::pair{value_at(song, lpf, 8), offsets_of(song, lpf)})
			    .to_equal(std::pair{std::numeric_limits<int32_t>::max(), std::vector<int64_t>{10, 30}});
			expect(set(song, lpf, 125)).to_equal(Error::NONE);
			expect(value_at(song, lpf, 8)).to_equal(145);
			end_step();
			spec::make_current(nullptr);
		});

		it("PatchCableEditUsesSameScalarOperation", _ {
			Loaded loaded = open({lpf(0x20000000)});
			expect(loaded.clips.size()).to_equal(std::size_t{1});
			if (loaded.clips.size() != 1) {
				return;
			}
			Song& song = *loaded.song;
			const project::ParamAddress route = route_of(loaded, loaded.clips[0]);
			expect(patch(song, loaded.owner, loaded.clips[0], kSource, kResonance, 0)).to_be_true();
			{
				const deluge::project::LaneWriteScope seed{deluge::project::LaneWrite::Fresh}; // the spec's seed
				project::set_route_baseline(song.project, loaded.owner, route.id, {.amount = 100}, deluge::edits::recorder());
			}
			deluge::model::follow_baselines(song, loaded.owner);
			seed(song, route, 125, {{0, 20}});
			expect(value_at(song, route, 0)).to_equal(145);
			expect(set(song, route, 150)).to_equal(Error::NONE);
			expect(std::pair{value_at(song, route, 0), offsets_of(song, route)})
			    .to_equal(std::pair{170, std::vector<int64_t>{20}});
			expect(song.project.baselines.route(loaded.owner, route.id).amount).to_equal(100);
			end_step();
			spec::make_current(nullptr);
		});

		it("a route's clip value past its range and back restores its curve", _ {
			Loaded loaded = open({lpf(0x20000000)});
			expect(loaded.clips.size()).to_equal(std::size_t{1});
			if (loaded.clips.size() != 1) {
				return;
			}
			Song& song = *loaded.song;
			const project::ParamAddress route = route_of(loaded, loaded.clips[0]);
			expect(patch(song, loaded.owner, loaded.clips[0], kSource, kResonance, k)).to_be_true();
			constexpr int64_t kNearTop = (int64_t{1} << 30) - 16;
			seed(song, route, kNearTop, {{0, 64}});
			grab(song, route, 0);
			// Both times the node plays past the top of a route's range: it plays the range's top, not the full range's
			expect(set(song, route, (int64_t{1} << 30) + 1000)).to_equal(Error::NONE);
			const int32_t past = deluge::players::shownValue(song, route);
			expect(set(song, route, kNearTop)).to_equal(Error::NONE);
			expect(std::pair{past, deluge::players::shownValue(song, route)})
			    .to_equal(std::pair{project::kCableDepthRange.max, project::kCableDepthRange.max});
			expect(std::pair{clip_value_of(song, route), offsets_of(song, route)})
			    .to_equal(std::pair{std::optional<int64_t>{kNearTop}, std::vector<int64_t>{64}});
			end_step();
			spec::make_current(nullptr);
		});

		// A curve already past the top of the range still plays the top after a smaller turn down while the song plays:
		// what plays is the curve's value at the playhead over the new clip value, not the clamped value moved (#5425's
		// clipValueChanged)
		it("a turn under a curve past the range's top plays the curve, not the clamped value moved", _ {
			const Transport saved;
			Transport::play();
			Loaded loaded = open({lpf(0x20000000)});
			expect(loaded.clips.size()).to_equal(std::size_t{1});
			if (loaded.clips.size() != 1) {
				return;
			}
			Song& song = *loaded.song;
			Clip& clip = *loaded.clips[0];
			const project::ParamAddress lpf = lpf_of(loaded, &clip);
			constexpr int64_t kClip = int64_t{INT32_MAX} - (int64_t{1} << 28);
			seed(song, lpf, kClip, {{0, int64_t{1} << 29}});
			alignas(ModelStackWithTimelineCounter) char memory[MODEL_STACK_MAX_SIZE];
			(void)loaded.synth->setActiveClip(setupModelStackWithTimelineCounter(memory, &song, &clip),
			                                  PgmChangeSend::NEVER);
			loaded.synth->bindPlayer();
			grab(song, lpf, 0);
			const int32_t played = loaded.synth->player().patched(params::LOCAL_LPF_FREQ);
			expect(set(song, lpf, kClip - (int64_t{1} << 27))).to_equal(Error::NONE);
			expect(std::pair{played, loaded.synth->player().patched(params::LOCAL_LPF_FREQ)})
			    .to_equal(std::pair{INT32_MAX, INT32_MAX});
			end_step();
			loaded.synth->player().unbind();
			spec::make_current(nullptr);
		});

		it("AClipValueEditRecordsTheValueAlone", _ {
			Loaded loaded = open({lpf(0x20000000), lpf(0x20000000)});
			expect(loaded.clips.size()).to_equal(std::size_t{2});
			if (loaded.clips.size() != 2) {
				return;
			}
			Song& song = *loaded.song;
			const project::ParamAddress route = route_of(loaded, loaded.clips[1]);
			expect(patch(song, loaded.owner, loaded.clips[1], kSource, kResonance, k)).to_be_true();
			seed(song, route, k, {{8, -k}, {16, 0}});
			end_step();
			const int32_t at_16 = value_at(song, route, 16);
			expect(set(song, route, 2 * k)).to_equal(Error::NONE);
			end_step();
			expect(pairs_of_newest_step()).to_equal(std::pair{std::size_t{0}, std::size_t{1}});
			expect(clip_value_of(song, route)).to_equal(std::optional<int64_t>{2 * k});
			expect(undo()).to_be_true();
			expect(std::pair{clip_value_of(song, route), value_at(song, route, 16)})
			    .to_equal(std::pair{std::optional<int64_t>{k}, at_16});
			expect(redo()).to_be_true();
			expect(clip_value_of(song, route)).to_equal(std::optional<int64_t>{2 * k});
			spec::make_current(nullptr);
		});

		it("UndoingAnEditWhichDeletedARouteRestoresItsPolarity", _ {
			Loaded loaded = open({lpf(0x20000000)});
			expect(loaded.clips.size()).to_equal(std::size_t{1});
			if (loaded.clips.size() != 1) {
				return;
			}
			Song& song = *loaded.song;
			Clip* clip = loaded.clips[0];
			const project::ParamAddress route = route_of(loaded, clip);
			const auto fallback = static_cast<CablePolarity>(PatchCable::getDefaultPolarity(kSource));
			const CablePolarity opposite =
			    fallback == CablePolarity::Bipolar ? CablePolarity::Unipolar : CablePolarity::Bipolar;
			expect(patch(song, loaded.owner, clip, kSource, kResonance, k, opposite)).to_be_true();
			end_step();
			expect(set(song, route, 0)).to_equal(Error::NONE);
			end_step();
			expect(route_polarity(song, loaded, clip).has_value()).to_equal(false);
			expect(undo()).to_be_true();
			expect(std::pair{route_polarity(song, loaded, clip), clip_value_of(song, route)})
			    .to_equal(std::pair{std::optional<uint8_t>{static_cast<uint8_t>(opposite)},
			                        std::optional<int64_t>{k}});
			expect(redo()).to_be_true();
			expect(route_polarity(song, loaded, clip).has_value()).to_equal(false);
			spec::make_current(nullptr);
		});

		// A run through zero removes the route and makes it again at its source's default polarity: undoing the run
		// puts back the route the step began with, its polarity too
		it("undoing a run of turns through zero restores the route's polarity", _ {
			Loaded loaded = open({lpf(0x20000000)});
			expect(loaded.clips.size()).to_equal(std::size_t{1});
			if (loaded.clips.size() != 1) {
				return;
			}
			Song& song = *loaded.song;
			Clip* clip = loaded.clips[0];
			const project::ParamAddress route = route_of(loaded, clip);
			const auto fallback = static_cast<CablePolarity>(PatchCable::getDefaultPolarity(kSource));
			const CablePolarity opposite =
			    fallback == CablePolarity::Bipolar ? CablePolarity::Unipolar : CablePolarity::Bipolar;
			expect(patch(song, loaded.owner, clip, kSource, kResonance, k, opposite)).to_be_true();
			end_step();
			expect(set(song, route, 0)).to_equal(Error::NONE);
			expect(set(song, route, 2 * k)).to_equal(Error::NONE);
			end_step();
			expect(undo()).to_be_true();
			expect(std::pair{route_polarity(song, loaded, clip), clip_value_of(song, route)})
			    .to_equal(std::pair{std::optional<uint8_t>{static_cast<uint8_t>(opposite)},
			                        std::optional<int64_t>{k}});
			spec::make_current(nullptr);
		});

		it("two turns in one step undo to the first's value", _ {
			Loaded loaded = fixture();
			expect(loaded.clips.size()).to_equal(std::size_t{1});
			if (loaded.clips.size() != 1) {
				return;
			}
			Song& song = *loaded.song;
			const project::ParamAddress lpf = lpf_of(loaded, loaded.clips[0]);
			end_step();
			expect(set(song, lpf, 150)).to_equal(Error::NONE);
			expect(set(song, lpf, 175)).to_equal(Error::NONE);
			end_step();
			expect(pairs_of_newest_step()).to_equal(std::pair{std::size_t{0}, std::size_t{1}});
			expect(undo()).to_be_true();
			expect(std::pair{clip_value_of(song, lpf), offsets_of(song, lpf)})
			    .to_equal(std::pair{std::optional<int64_t>{125}, std::vector<int64_t>{10, 30}});
			spec::make_current(nullptr);
		});
	});

	context("controls over automation", _ {
		it("AutomatedControlReadsChoosePresetClipOrLiveValue", _ {
			Loaded loaded = fixture();
			expect(loaded.clips.size()).to_equal(std::size_t{1});
			if (loaded.clips.size() != 1) {
				return;
			}
			Song& song = *loaded.song;
			Clip& clip = *loaded.clips[0];
			const project::ParamAddress lpf = lpf_of(loaded, &clip);
			expect(facts().param_value(lpf)).to_equal(std::optional<int32_t>{125});
			link(song, *loaded.synth);
			expect(facts().param_value(lpf)).to_equal(std::optional<int32_t>{100});
			link(song, *loaded.synth, false);
			const Transport saved;
			Transport::record(clip);
			expect(facts().param_value(lpf)).to_equal(std::optional<int32_t>{deluge::players::shownValue(song, lpf)});
			clip.armedForRecording = false;
			spec::make_current(nullptr);
		});

		it("a knob's indicator shows the clip value stopped, as a turn reads it", _ {
			Loaded loaded = fixture();
			expect(loaded.clips.size()).to_equal(std::size_t{1});
			if (loaded.clips.size() != 1) {
				return;
			}
			const project::ParamAddress lpf = lpf_of(loaded, loaded.clips[0]);
			constexpr uint32_t kAtPlayhead = 0xFFFFFFFF;
			expect(std::pair{facts().param_value_shown(lpf, kAtPlayhead), facts().param_value_at(lpf, kAtPlayhead)})
			    .to_equal(std::pair{std::optional<int32_t>{125}, std::optional<int32_t>{125}});
			spec::make_current(nullptr);
		});

		it("ScalarReadsDoNotRequireAutomationOrAllocateCurveStorage", _ {
			Loaded loaded = open({lpf(0x20000000)});
			expect(loaded.clips.size()).to_equal(std::size_t{1});
			if (loaded.clips.size() != 1) {
				return;
			}
			Song& song = *loaded.song;
			const project::ParamAddress lpf = lpf_of(loaded, loaded.clips[0]);
			expect(facts().param_value(lpf)).to_equal(std::optional<int32_t>{0x20000000});
			expect(facts().param_value(route_of(loaded, loaded.clips[0]))).to_equal(std::optional<int32_t>{});
			expect(route_polarity(song, loaded, loaded.clips[0])).to_equal(std::optional<uint8_t>{});
			expect(offsets_of(song, lpf)).to_equal(std::vector<int64_t>{});
			spec::make_current(nullptr);
		});

		it("a gold knob over automation moves the curve, stopped", _ {
			Loaded loaded = fixture();
			expect(loaded.clips.size()).to_equal(std::size_t{1});
			if (loaded.clips.size() != 1) {
				return;
			}
			Song& song = *loaded.song;
			const project::ParamAddress lpf = lpf_of(loaded, loaded.clips[0]);
			expect(turn(lpf, 150)).to_equal(true);
			expect(std::pair{clip_value_of(song, lpf), offsets_of(song, lpf)})
			    .to_equal(std::pair{std::optional<int64_t>{150}, std::vector<int64_t>{10, 30}});
			expect(value_at(song, lpf, 8)).to_equal(170);
			end_step();
			spec::make_current(nullptr);
		});

		it("a gold knob over automation moves the curve while playing, with no override", _ {
			Loaded loaded = fixture();
			expect(loaded.clips.size()).to_equal(std::size_t{1});
			if (loaded.clips.size() != 1) {
				return;
			}
			Song& song = *loaded.song;
			const project::ParamAddress lpf = lpf_of(loaded, loaded.clips[0]);
			end_step();
			const Transport saved;
			Transport::play();
			expect(turn(lpf, 150)).to_equal(true);
			expect(std::pair{clip_value_of(song, lpf), offsets_of(song, lpf)})
			    .to_equal(std::pair{std::optional<int64_t>{150}, std::vector<int64_t>{10, 30}});
			expect(overridden(song, lpf)).to_equal(false);
			end_step();
			expect(pairs_of_newest_step()).to_equal(std::pair{std::size_t{0}, std::size_t{1}});
			spec::make_current(nullptr);
		});

		it("a turn over automation while playing is saved with the song", _ {
			Loaded loaded = fixture();
			expect(loaded.clips.size()).to_equal(std::size_t{1});
			if (loaded.clips.size() != 1) {
				return;
			}
			Song& song = *loaded.song;
			const project::ParamAddress lpf = lpf_of(loaded, loaded.clips[0]);
			{
				const Transport saved;
				Transport::play();
				expect(turn(lpf, 150)).to_equal(true);
				end_step();
			}
			Song* again = spec::load_song(spec::saved_json(song), deluge::storage::DocumentFormat::JSON);
			expect(again).not_().to_be_null();
			if (again == nullptr) {
				return;
			}
			SoundInstrument* synth = spec::first_synth(*again);
			const std::vector<Clip*> clips = clips_of(*again, synth);
			expect(clips.size()).to_equal(std::size_t{1});
			if (synth == nullptr || clips.size() != 1) {
				return;
			}
			const project::ParamAddress reloaded{.owner = project::OwnerId::instrument(*synth->id()),
			                                     .space = project::ParamSpace::ENGINE,
			                                     .id = ip::kLpfFrequency,
			                                     .clip_id = clips[0]->id()};
			expect(std::pair{clip_value_of(*again, reloaded), offsets_of(*again, reloaded)})
			    .to_equal(std::pair{std::optional<int64_t>{150}, std::vector<int64_t>{10, 30}});
			spec::make_current(nullptr);
		});

		it("a run of turns while playing undoes in one step to the curve it moved", _ {
			Loaded loaded = fixture();
			expect(loaded.clips.size()).to_equal(std::size_t{1});
			if (loaded.clips.size() != 1) {
				return;
			}
			Song& song = *loaded.song;
			const project::ParamAddress lpf = lpf_of(loaded, loaded.clips[0]);
			end_step();
			const Transport saved;
			Transport::play();
			for (const int32_t value : {150, 160, 170}) {
				expect(turn(lpf, value)).to_equal(true);
			}
			end_step();
			expect(pairs_of_newest_step()).to_equal(std::pair{std::size_t{0}, std::size_t{1}});
			expect(undo()).to_equal(true);
			expect(std::pair{clip_value_of(song, lpf), value_at(song, lpf, 8)})
			    .to_equal(std::pair{std::optional<int64_t>{125}, 145});
			spec::make_current(nullptr);
		});

		it("a menu's write over automation moves the curve", _ {
			Loaded loaded = fixture();
			expect(loaded.clips.size()).to_equal(std::size_t{1});
			if (loaded.clips.size() != 1) {
				return;
			}
			Song& song = *loaded.song;
			const project::ParamAddress lpf = lpf_of(loaded, loaded.clips[0]);
			expect(menu_write(loaded, loaded.clips[0], 150)).to_equal(true);
			expect(std::pair{clip_value_of(song, lpf), offsets_of(song, lpf)})
			    .to_equal(std::pair{std::optional<int64_t>{150}, std::vector<int64_t>{10, 30}});
			end_step();
			spec::make_current(nullptr);
		});

		it("a cable menu's strength over an automated route moves its curve", _ {
			Loaded loaded = open({lpf(0x20000000)});
			expect(loaded.clips.size()).to_equal(std::size_t{1});
			if (loaded.clips.size() != 1) {
				return;
			}
			Song& song = *loaded.song;
			const project::ParamAddress route = route_of(loaded, loaded.clips[0]);
			expect(patch(song, loaded.owner, loaded.clips[0], kSource, kResonance, k)).to_be_true();
			seed(song, route, k, {{0, 64}});
			expect(cable_menu(loaded, loaded.clips[0], 2 * k)).to_equal(true);
			expect(std::pair{clip_value_of(song, route), offsets_of(song, route)})
			    .to_equal(std::pair{std::optional<int64_t>{2 * k}, std::vector<int64_t>{64}});
			end_step();
			spec::make_current(nullptr);
		});

		it("a learned knob over automation moves the curve and marks nothing edited", _ {
			Loaded loaded = fixture();
			expect(loaded.clips.size()).to_equal(std::size_t{1});
			if (loaded.clips.size() != 1) {
				return;
			}
			Song& song = *loaded.song;
			const project::ParamAddress lpf = lpf_of(loaded, loaded.clips[0]);
			loaded.synth->editedByUser = false;
			expect(turn(lpf, 150, Resolution::Learned)).to_equal(true);
			expect(std::pair{clip_value_of(song, lpf), offsets_of(song, lpf)})
			    .to_equal(std::pair{std::optional<int64_t>{150}, std::vector<int64_t>{10, 30}});
			expect(loaded.synth->editedByUser).to_equal(false);
			end_step();
			spec::make_current(nullptr);
		});

		it("an unautomated knob turn records the clip value alone", _ {
			Loaded loaded = open({lpf(0x20000000)});
			expect(loaded.clips.size()).to_equal(std::size_t{1});
			if (loaded.clips.size() != 1) {
				return;
			}
			Song& song = *loaded.song;
			const project::ParamAddress lpf = lpf_of(loaded, loaded.clips[0]);
			end_step();
			expect(turn(lpf, 0x30000000)).to_equal(true);
			end_step();
			expect(pairs_of_newest_step())
			    .to_equal(std::pair{std::size_t{0}, std::size_t{1}});
			expect(undo()).to_equal(true);
			expect(clip_value_of(song, lpf)).to_equal(std::optional<int64_t>{0x20000000});
			spec::make_current(nullptr);
		});

		it("a held pad or a mod region still writes the region", _ {
			Loaded loaded = fixture();
			expect(loaded.clips.size()).to_equal(std::size_t{1});
			if (loaded.clips.size() != 1) {
				return;
			}
			Song& song = *loaded.song;
			const project::ParamAddress lpf = lpf_of(loaded, loaded.clips[0]);
			end_step();
			expect(turn(lpf, 150, Resolution::Knob, 0, 8)).to_equal(true);
			actionLogger.closeAction(ActionType::NOTE_EDIT);
			// The region's step snapshots the lane, as a pad's write always has
			expect(std::pair{value_at(song, lpf, 0), records_of_newest_step()})
			    .to_equal(std::pair{150, std::pair{std::size_t{1}, std::size_t{1}}});
			spec::make_current(nullptr);
		});

		it("while recording a turn still records", _ {
			Loaded loaded = open({lpf(0x20000000)});
			expect(loaded.clips.size()).to_equal(std::size_t{1});
			if (loaded.clips.size() != 1) {
				return;
			}
			Song& song = *loaded.song;
			Clip& clip = *loaded.clips[0];
			const project::ParamAddress lpf = lpf_of(loaded, &clip);
			const Transport saved;
			Transport::record(clip);
			expect(turn(lpf, 0x30000000)).to_equal(true);
			deluge::modulation::commitRecording(song);
			expect(offsets_of(song, lpf).empty()).to_equal(false);
			clip.armedForRecording = false;
			spec::make_current(nullptr);
		});

		// #5425's recordsAutomation asks the song's timeline for its own set: an arrangement recording records a song
		// param's turn, which leaves its clip value where it was
		it("a song param turned while the arrangement records leaves its clip value", _ {
			Loaded loaded = open({lpf(0x20000000)});
			expect(loaded.clips.size()).to_equal(std::size_t{1});
			if (loaded.clips.size() != 1) {
				return;
			}
			Song& song = *loaded.song;
			const project::ParamAddress volume{.owner = project::OwnerId::song(),
			                                   .space = project::ParamSpace::ENGINE,
			                                   .id = deluge::host::chains::param::kVolume};
			const std::optional<int64_t> before = clip_value_of(song, volume);
			const Transport saved;
			Transport::play();
			playbackHandler.recording = RecordingMode::ARRANGEMENT;
			expect(turn(volume, 0x30000000)).to_equal(true);
			expect(clip_value_of(song, volume)).to_equal(before);
			spec::make_current(nullptr);
		});

		// A clip-value edit is an edit outside the record queue: the take open on the lane ends first, so committing it
		// later carries nothing of the clip value it held back over the edit
		it("a clip-value edit after recording stops outlives the take's commit", _ {
			Loaded loaded = open({lpf(0x20000000)});
			expect(loaded.clips.size()).to_equal(std::size_t{1});
			if (loaded.clips.size() != 1) {
				return;
			}
			Song& song = *loaded.song;
			Clip& clip = *loaded.clips[0];
			const project::ParamAddress lpf = lpf_of(loaded, &clip);
			const Transport saved;
			Transport::record(clip);
			expect(turn(lpf, 0x30000000)).to_equal(true);
			playbackHandler.recording = RecordingMode::OFF;
			expect(turn(lpf, 0x10000000)).to_equal(true);
			const std::optional<int64_t> edited = clip_value_of(song, lpf);
			deluge::modulation::commitRecording(song);
			expect(clip_value_of(song, lpf)).to_equal(edited);
			clip.armedForRecording = false;
			spec::make_current(nullptr);
		});

		it("a run of turns across the count-in's end is a clip-value step, then a take", _ {
			Loaded loaded = open({lpf(0x20000000)});
			expect(loaded.clips.size()).to_equal(std::size_t{1});
			if (loaded.clips.size() != 1) {
				return;
			}
			Song& song = *loaded.song;
			Clip& clip = *loaded.clips[0];
			const project::ParamAddress lpf = lpf_of(loaded, &clip);
			end_step();
			const Transport saved;
			expect(turn(lpf, 0x30000000)).to_equal(true);
			expect(turn(lpf, 0x31000000)).to_equal(true);
			expect(std::pair{clip_value_of(song, lpf), pairs_of_newest_step()})
			    .to_equal(std::pair{std::optional<int64_t>{0x31000000}, std::pair{std::size_t{0}, std::size_t{1}}});
			// The count-in runs: a turn still edits the clip value, no take begun
			Transport::record(clip);
			const int32_t count_in = playbackHandler.ticksLeftInCountIn;
			playbackHandler.ticksLeftInCountIn = 96;
			expect(turn(lpf, 0x32000000)).to_equal(true);
			expect(std::pair{clip_value_of(song, lpf), offsets_of(song, lpf).empty()})
			    .to_equal(std::pair{std::optional<int64_t>{0x32000000}, true});
			// The count-in ends: the next turn records into the take (what a take does to the clip value is the
			// recording's, not layered editing's)
			playbackHandler.ticksLeftInCountIn = 0;
			expect(turn(lpf, 0x40000000)).to_equal(true);
			deluge::modulation::commitRecording(song);
			playbackHandler.ticksLeftInCountIn = count_in;
			expect(offsets_of(song, lpf).empty()).to_equal(false);
			clip.armedForRecording = false;
			spec::make_current(nullptr);
		});

		// #5425's setValueForLiveInput ends in setLiveValue: once the take has written nodes the lane is automated, so
		// the recorded value plays and the clip value under it stays; a delete then reveals the clip value before the
		// take, not the last value recorded
		it("a take leaves the clip value under the automation it records", _ {
			Loaded loaded = open({lpf(0x20000000)});
			expect(loaded.clips.size()).to_equal(std::size_t{1});
			if (loaded.clips.size() != 1) {
				return;
			}
			Song& song = *loaded.song;
			Clip& clip = *loaded.clips[0];
			const project::ParamAddress lpf = lpf_of(loaded, &clip);
			const std::optional<int64_t> before = clip_value_of(song, lpf);
			const Transport saved;
			Transport::record(clip);
			expect(turn(lpf, 0x40000000)).to_equal(true);
			expect(turn(lpf, 0x48000000)).to_equal(true);
			deluge::modulation::commitRecording(song);
			expect(offsets_of(song, lpf).empty()).to_equal(false);
			expect(clip_value_of(song, lpf)).to_equal(before);
			clip.armedForRecording = false;
			spec::make_current(nullptr);
		});

		it("affect entire moves each drum's clip value in one step", _ {
			Song* song = spec::load_song(doubled_kit_song());
			expect(song).not_().to_be_null();
			if (song == nullptr) {
				return;
			}
			spec::make_current(song);
			deluge::app::change_root(deluge::ui::scenes::root_kind::kSession);
			Kit* kit = nullptr;
			for (Output* output = song->live.media.first_output; output != nullptr; output = output->next) {
				if (output->type == OutputType::KIT) {
					kit = static_cast<Kit*>(output);
					break;
				}
			}
			const std::vector<Clip*> clips = kit != nullptr ? clips_of(*song, kit) : std::vector<Clip*>{};
			std::vector<Drum*> drums;
			if (kit != nullptr) {
				for (Drum* drum : kit->drums()) {
					if (drum->type == DrumType::SOUND && drum->id()) {
						drums.push_back(drum);
					}
				}
			}
			expect(std::pair{clips.size(), drums.size()}).to_equal(std::pair{std::size_t{2}, std::size_t{2}});
			if (clips.size() != 2 || drums.size() != 2) {
				return;
			}
			const auto lpf_for = [&](const Drum* drum) {
				return project::ParamAddress{.owner = project::OwnerId::drum(*drum->id()),
				                             .space = project::ParamSpace::ENGINE,
				                             .id = ip::kLpfFrequency,
				                             .clip_id = clips[0]->id()};
			};
			const project::ParamAddress automated = lpf_for(drums[0]);
			const project::ParamAddress plain = lpf_for(drums[1]);
			const std::optional<int64_t> automated_before = clip_value_of(*song, automated);
			const std::optional<int64_t> plain_before = clip_value_of(*song, plain);
			seed(*song, automated, automated_before.value_or(0), {{0, 64}});
			end_step();
			const bind::Addresses where{.slot = project::SlotAddress{project::SlotAddress::Kind::DRUM, *drums[0]->id()},
			                            .kit_output = *kit->id(),
			                            .affect_entire = true,
			                            .clip = project::ClipAddress{clips[0]->id()}};
			expect(deluge::ports::host_ports().writes->write(
			           {.target = {.kind = bind::Target::Kind::PARAM, .param = ip::kLpfFrequency},
			            .where = where,
			            .param_value = 0x30000000}))
			    .to_equal(true);
			end_step();
			expect(std::pair{clip_value_of(*song, automated), clip_value_of(*song, plain)})
			    .to_equal(std::pair{std::optional<int64_t>{0x30000000}, std::optional<int64_t>{0x30000000}});
			expect(offsets_of(*song, automated)).to_equal(std::vector<int64_t>{64});
			expect(edit_records_of_newest_step()).to_equal(std::size_t{2});
			expect(undo()).to_equal(true);
			expect(std::pair{clip_value_of(*song, automated), clip_value_of(*song, plain)})
			    .to_equal(std::pair{automated_before, plain_before});
			spec::make_current(nullptr);
		});
	});
	it("republishes a lane by its version: one that keeps its version keeps its copy, one written anew is copied", _ {
		Loaded loaded = fixture();
		expect(loaded.clips.size()).to_equal(std::size_t{1});
		if (loaded.clips.size() != 1) {
			return;
		}
		const project::ParamAddress lpf = lpf_of(loaded, loaded.clips[0]);
		const std::optional<deluge::bridge::LaneTarget> lane = deluge::bridge::lane_exact(*loaded.song, lpf);
		expect(lane.has_value()).to_be_true();
		if (lane) {
			const auto published = [&] {
				deluge::modulation::markLanesChanged(*lane->collection);
				deluge::modulation::publishDirtyLanes(true);
				const deluge::modulation::LaneSnapshot* snapshot = lane->collection->newest();
				return snapshot != nullptr ? snapshot->find(lane->param_id) : nullptr;
			};
			const deluge::modulation::PublishedLane* first = published();
			expect(first).not_().to_be_null();
			expect(published()).to_equal(first);
			{
				// The same nodes, written anew: a new version
				const deluge::project::LaneWriteScope scope{deluge::project::LaneWrite::Runtime}; // no step holds it
				(void)deluge::bridge::doc_of(*lane)->write_nodes();
			}
			expect(published()).not_().to_equal(first);
		}
		spec::make_current(nullptr);
	});
});
// clang-format on

CPPSPEC_SPEC(layered_editing)
