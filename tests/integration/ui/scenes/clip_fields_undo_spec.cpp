#include "app/hosts.h"
#include "definitions_cxx.hpp"
#include "memory/heaps.h"
#include "model/action/action.h"
#include "model/action/action_logger.h"
#include "model/channel/recording_changes.h"
#include "model/clip/audio_clip.h"
#include "model/clip/clip_writes.h"
#include "model/clip/instrument_clip.h"
#include "model/consequence/consequence.h"
#include "model/consequence/consequence_edit.h"
#include "model/edits/change_scale.h"
#include "model/edits/edit.h"
#include "model/edits/multiply_clip.h"
#include "model/edits/record_pairs.h"
#include "model/edits/recording.h"
#include "model/edits/reversible_edit.h"
#include "model/edits/sample_writes.h"
#include "model/edits/scale_change_request.h"
#include "model/edits/setting_edit.h"
#include "model/edits/setting_step.h"
#include "model/edits/track_edits.h"
#include "model/model_stack.h"
#include "model/project_bridge/setting_projection.h"
#include "model/project_bridge/topology_bridge.h"
#include "model/session/session_model.h"
#include "model/song/song.h"
#include "modulation/action/action_type.h"
#include "modulation/params/param_set.h"
#include "ports/host_ports.h"
#include "ports/session_edits.h"
#include "project/capture_stores.h"
#include "project/captured_versions.h"
#include "project/clip_address.h"
#include "project/doc_clip_fields.h"
#include "project/lane_write_scope.h"
#include "project/sequence_direction.h"
#include "project/setting_group.h"
#include "project/topology/ids.h"
#include "support/instrument_clip_rig.h"
#include "support/note_edit_rig.h"
#include "support/root_view_is.h"
#include "support/session_song.h"
#include "support/song_fixture.h"
#include "ui/scenes/bind/ports/clip_edits.h"
#include "ui/scenes/bind/ports/launch_actions.h"
#include "ui/scenes/bind/ports/session_edits.h"
#include "ui/scenes/bind/target.h"
#include "ui/scenes/root_kinds.h"
#include "util/render_model_writes.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>

#include "cppspec.hpp"
#include "support/spec_main.h"

import deluge.serialization.value;
import deluge.project.transaction;

using namespace deluge::ui::scenes;
namespace project = deluge::project;
namespace ne = deluge::ui::test::note_edit;
namespace ic = deluge::ui::test::instrument_clip;

namespace {

/// The clip-field pairs @p step's records hold.
const project::PairsOf<project::ClipFieldRecords>* clip_pairs_in(const Action* step) {
	for (const Consequence* c = step != nullptr ? step->firstConsequence : nullptr; c != nullptr; c = c->next) {
		if (c->type != Consequence::CONSEQUENCE_EDIT) {
			continue;
		}
		const auto* record =
		    dynamic_cast<const deluge::edits::RecordPairs*>(static_cast<const ConsequenceEdit*>(c)->inverse());
		if (record != nullptr && !record->pairs().of<project::ClipFieldRecords>().empty()) {
			return &record->pairs().of<project::ClipFieldRecords>();
		}
	}
	return nullptr;
}

/// How many clip-field pairs @p step's records hold.
std::size_t clip_pairs_count(const Action* step) {
	const auto* pairs = clip_pairs_in(step);
	return pairs != nullptr ? pairs->size() : 0;
}

/// @brief Renames the clip @p clip through the app's sink, as the rename UI does.
bool rename(const InstrumentClip& clip, const std::string& name) {
	const bind::Target target{
	    .kind = bind::Target::Kind::MODEL, .path = "name", .group = project::SettingGroupId::CLIP};
	const bind::Addresses where{.clip = project::ClipAddress{.clip_id = clip.id()}};
	return deluge::ports::host_ports().writes->write_text(target, where, name);
}

bool undo() {
	return actionLogger.revert(BEFORE, false, false);
}

bool redo() {
	return actionLogger.revert(AFTER, false, false);
}

/// @brief A user's write of the clip setting @p path in @p group, as a menu's turn commits it: a setting step.
void set_clip(const InstrumentClip& clip, project::SettingGroupId group, std::string_view path,
              deluge::serialization::Value value) {
	const project::SettingAddress address{.group = group, .owner = project::ClipAddress{.clip_id = clip.id()}};
	applySettingEdit(address, path, std::move(value),
	                 deluge::edits::setting_step(deluge::edits::setting_run(std::pair{clip.id(), std::string{path}})));
}

/// @return The steps the history holds to undo.
std::size_t steps() {
	std::size_t count = 0;
	for (const Action* step = actionLogger.firstAction[BEFORE]; step != nullptr; step = step->nextAction) {
		count++;
	}
	return count;
}

/// A synth song made current with the session view up and no history: torn down in reverse.
struct Rig {
	spec::SongFixture f;
	Song* saved = currentSong;
	explicit Rig(spec::SongFixture fixture = spec::make_synth_song()) : f{std::move(fixture)} {
		spec::make_current(f.song);
		deluge::app::change_root(deluge::ui::scenes::root_kind::kSession);
		deluge::channel::forget_recording_changes_of(*f.song);
		actionLogger.deleteAllLogs();
	}
	~Rig() {
		actionLogger.deleteAllLogs();
		deluge::app::take_down_uis();
		spec::make_current(saved);
	}
	Rig(const Rig&) = delete;
	Rig& operator=(const Rig&) = delete;
	Rig(Rig&&) = delete;
	Rig& operator=(Rig&&) = delete;
};

} // namespace

// clang-format off
describe clip_fields_undo("a clip's fields undone by its record", ${
	it("files a step for a clip's rename that holds the clip's fields", _ {
		const Rig r;
		const std::string old_name = r.f.clip->fields().name;
		expect(rename(*r.f.clip, "VERSE")).to_be_true();
		const auto* pairs = clip_pairs_in(actionLogger.firstAction[BEFORE]);
		expect(pairs).not_().to_be_null();
		if (pairs == nullptr) {
			return;
		}
		expect(pairs->size()).to_equal(1UZ);
		expect((*pairs)[0].before->name).to_equal(old_name);
	});

	it("lets the render lengthen a recording clip after a setting's step, with no allocation", _ {
		const Rig r;
		const std::string old_name = r.f.clip->fields().name;
		const int32_t length = r.f.clip->loopLength();
		expect(rename(*r.f.clip, "VERSE")).to_be_true();
		std::size_t noted = 0;
		uint32_t allocations = 0;
		{
			// An edit's frame and scope open on the UI thread as the render comes in
			deluge::project::Transaction transaction{r.f.song->project};
			const deluge::edits::RecordInto recording{transaction};
			const project::LaneWriteScope scope{project::LaneWrite::Edit};
			allocations = deluge::render_model_allocations();
			deluge::memory::noteRenderBlock(true);
			r.f.clip->extend_playback(length * 2); // a take's extend, as Clip::posReachedEnd makes it
			deluge::channel::note_recording_change({.kind = deluge::channel::RecordingChange::Kind::CLIP_EXTENDED,
			                                        .clip = project::ClipId{r.f.clip->id()},
			                                        .new_length = static_cast<uint32_t>(length * 2)});
			deluge::memory::noteRenderBlock(false);
			allocations = deluge::render_model_allocations() - allocations;
			noted = transaction.take().of<project::ClipFieldRecords>().size();
		}
		expect(allocations).to_equal(0U);
		expect(noted).to_equal(0UZ);
		expect(r.f.clip->loopLength()).to_equal(length); // the record: the drain writes it
		deluge::channel::record_recording_changes(*r.f.song); // the drain files the take's step
		expect(r.f.clip->loopLength()).to_equal(length * 2);
		expect(undo()).to_be_true();
		expect(r.f.clip->loopLength()).to_equal(length);
		expect(undo()).to_be_true();
		expect(r.f.clip->fields().name).to_equal(old_name);
	});

	it("undoes a setting made between a take's extend and its drain, and the take before it", _ {
		const Rig r;
		const std::string old_name = r.f.clip->fields().name;
		const int32_t length = r.f.clip->loopLength();
		deluge::memory::noteRenderBlock(true);
		r.f.clip->extend_playback(length * 2); // the render extends the take: noted, not drained yet
		deluge::channel::note_recording_change({.kind = deluge::channel::RecordingChange::Kind::CLIP_EXTENDED,
		                                        .clip = project::ClipId{r.f.clip->id()},
		                                        .new_length = static_cast<uint32_t>(length * 2)});
		deluge::memory::noteRenderBlock(false);
		expect(rename(*r.f.clip, "VERSE")).to_be_true();
		deluge::channel::record_recording_changes(*r.f.song);
		expect(undo()).to_be_true();
		expect(undo()).to_be_true();
		expect(r.f.clip->fields().name).to_equal(old_name);
		expect(r.f.clip->loopLength()).to_equal(length);
	});

	it("undoes a colour step after a later write of another field that no step holds", _ {
		const Rig r;
		const int16_t before = r.f.clip->colourOffset();
		expect(deluge::ports::host_ports().clip_writes->recolour_clip(
		           project::ClipAddress{.clip_id = r.f.clip->id()}, 2))
		    .to_be_true();
		{
			const project::LaneWriteScope seed{project::LaneWrite::Fresh}; // a write no step holds
			r.f.clip->setSection(5);
		}
		expect(undo()).to_be_true();
		expect(r.f.clip->colourOffset()).to_equal(before);
		expect(r.f.clip->section()).to_equal(uint8_t{5});
	});

	it("undoes a MIDI clip's first arp write and the program step before it", _ {
		const Rig r{spec::make_midi_song()};
		const uint8_t program = r.f.clip->midiPGM;
		const ArpMode mode = r.f.clip->arpSettings.mode;
		auto& sink = *deluge::ports::host_ports().writes;
		const bind::Addresses where{.clip = project::ClipAddress{.clip_id = r.f.clip->id()}};
		const auto menu = [&](project::SettingGroupId group, std::string_view path, int32_t value) {
			return sink.write({.target = {.kind = bind::Target::Kind::MODEL, .path = path, .group = group},
			                   .where = where,
			                   .menu_value = value});
		};
		expect(menu(project::SettingGroupId::CLIP_VALUES, "midiPGM", 5)).to_be_true();
		sink.end_run();
		expect(menu(project::SettingGroupId::CLIP_ARP, "arpeggiator/arpMode", mode == ArpMode::OFF ? 1 : 0)).to_be_true();
		expect(undo()).to_be_true();
		expect(r.f.clip->arpSettings.mode).to_equal(mode);
		expect(undo()).to_be_true();
		expect(r.f.clip->midiPGM).to_equal(program);
	});

	it("undoes a clip's move to another synth, and the arp step before it", _ {
		const Rig r;
		InstrumentClip* const other = deluge::ui::test::session::detail::add_instrument_clip(r.f.song, OutputType::SYNTH, 0);
		{
			const project::LaneWriteScope seed{project::LaneWrite::Fresh}; // the spec's seed
			deluge::model::clip_writes::adopt_all(*r.f.song);
			deluge::bridge::refresh_topology(*r.f.song);
		}
		Output* const synth = other->output;
		alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
		(void)synth->setActiveClip(setupModelStackWithTimelineCounter(memory, r.f.song, other), PgmChangeSend::NEVER);
		actionLogger.deleteAllLogs();
		const ArpPreset preset = r.f.clip->arpSettings.preset;
		set_clip(*r.f.clip, project::SettingGroupId::CLIP_ARP, "arpeggiator/preset",
		         deluge::serialization::Value::make_text("down"));
		expect(steps()).to_equal(1UZ);
		deluge::edits::Context ctx{*r.f.song, r.f.song->project};
		expect(deluge::edits::move_clip_to_output(ctx, *r.f.clip, *synth, deluge::edits::kTrackStep)).to_equal(Error::NONE);
		expect(r.f.clip->output).to_equal(synth);
		expect(undo()).to_be_true();
		expect(r.f.clip->output).to_equal(static_cast<Output*>(r.f.instrument));
		expect(r.f.clip->arpSettings.preset).to_equal(ArpPreset::DOWN);
		expect(undo()).to_be_true();
		expect(r.f.clip->arpSettings.preset).to_equal(preset);
	});

	it("leaves a MIDI clip's arp playing on as a colour undo puts the colour back", _ {
		const Rig r{spec::make_midi_song()};
		expect(deluge::ports::host_ports().clip_writes->recolour_clip(
		           project::ClipAddress{.clip_id = r.f.clip->id()}, 2))
		    .to_be_true();
		r.f.clip->arpSettings.flagForceArpRestart = false;
		expect(undo()).to_be_true();
		expect(r.f.clip->arpSettings.flagForceArpRestart).to_be_false();
	});

	it("keeps the history through an arp seed that changes nothing, where no step holds it", _ {
		const Rig r;
		expect(rename(*r.f.clip, "VERSE")).to_be_true();
		const project::SettingAddress arp{.group = project::SettingGroupId::CLIP_ARP,
		                                  .owner = project::ClipAddress{.clip_id = r.f.clip->id()}};
		deluge::bridge::seedArpRecordAt(*r.f.song, arp); // the clip's record holds its arp already
		{
			const project::LaneWriteScope unrecorded{project::LaneWrite::Unrecorded};
			deluge::bridge::seedArpRecordAt(*r.f.song, arp);
		}
		actionLogger.settle(); // the end of the job: a write no step holds drops the history here
		expect(steps()).to_equal(1UZ);
	});

	it("gives a clip that comes back from its deletion the fields its record holds", _ {
		const Rig r;
		const uint32_t id = r.f.clip->id();
		const auto made = deluge::ports::session_edits().clone_clip(project::ClipAddress{.clip_id = id},
		                                                                      bind::ClipPlace{.row = 1});
		expect(made.has_value()).to_be_true();
		if (!made) {
			return;
		}
		currentSong->setCurrentClip(currentSong->clipForId(made->clip_id)); // the view leaves the clip, which goes
		expect(deluge::ports::session_edits().delete_clip(project::ClipAddress{.clip_id = id}).has_value())
		    .to_be_true();
		r.f.clip->docClip_->fields.name = "KEPT"; // its record, written while no list holds the clip
		expect(undo()).to_be_true();
		expect(r.f.clip->name).to_equal(std::string{"KEPT"});
	});

	it("gives a cloned clip fields of its own", _ {
		const Rig r;
		const std::string old_name = r.f.clip->fields().name;
		const auto made = deluge::ports::session_edits().clone_clip(
		    project::ClipAddress{.clip_id = r.f.clip->id()}, bind::ClipPlace{.row = 1});
		expect(made.has_value()).to_be_true();
		if (!made) {
			return;
		}
		expect(clip_pairs_count(actionLogger.firstAction[BEFORE])).to_equal(0UZ); // a new clip's fields are fresh
		auto* copy = static_cast<InstrumentClip*>(currentSong->clipForId(made->clip_id));
		expect(copy).not_().to_be_null();
		if (copy == nullptr) {
			return;
		}
		expect(rename(*copy, "CHORUS")).to_be_true();
		expect(r.f.clip->fields().name).to_equal(old_name);
		expect(copy->fields().name).to_equal(std::string{"CHORUS"});
		expect(clip_pairs_count(actionLogger.firstAction[BEFORE])).to_equal(1UZ);
		expect(undo()).to_be_true(); // the clone's rename
		expect(copy->fields().name).to_equal(old_name);
		expect(undo()).to_be_true(); // the clone
		expect(redo()).to_be_true();
		expect(redo()).to_be_true();
		const auto* back = currentSong->clipForId(made->clip_id);
		expect(back).not_().to_be_null();
		if (back != nullptr) {
			expect(back->fields().name).to_equal(std::string{"CHORUS"});
		}
		expect(undo()).to_be_true();
		expect(undo()).to_be_true();
		expect(rename(*r.f.clip, "VERSE")).to_be_true(); // the source's own record still steps
		expect(undo()).to_be_true();
		expect(r.f.clip->fields().name).to_equal(old_name);
	});
	it("undoes a clip's rename, the name the UI shows with it", _ {
		const Rig r;
		const std::string old_name = r.f.clip->fields().name;
		expect(rename(*r.f.clip, "VERSE")).to_be_true();
		expect(r.f.clip->name).to_equal(std::string{"VERSE"});
		expect(undo()).to_be_true();
		expect(r.f.clip->fields().name).to_equal(old_name);
		expect(r.f.clip->name).to_equal(old_name);
	});

	it("undoes a clip's direction", _ {
		const Rig r;
		set_clip(*r.f.clip, project::SettingGroupId::CLIP, "sequenceDirection",
		         deluge::serialization::Value::make_text(std::string{project::to_string(SequenceDirection::REVERSE)}));
		expect(r.f.clip->sequenceDirectionMode).to_equal(SequenceDirection::REVERSE);
		expect(undo()).to_be_true();
		expect(r.f.clip->fields().sequence_direction).to_equal(SequenceDirection::FORWARD);
		expect(r.f.clip->sequenceDirectionMode).to_equal(SequenceDirection::FORWARD);
	});

	it("undoes a clip's MIDI program", _ {
		const Rig r{spec::make_midi_song()};
		const uint8_t before = r.f.clip->midiPGM;
		set_clip(*r.f.clip, project::SettingGroupId::CLIP_VALUES, "midiPGM", deluge::serialization::Value::make_integer(5));
		expect(r.f.clip->midiPGM).to_equal(uint8_t{5});
		expect(undo()).to_be_true();
		expect(r.f.clip->midiPGM).to_equal(before);
	});

	it("undoes a clip's arp mode", _ {
		const Rig r;
		const ArpMode before = r.f.clip->arpSettings.mode;
		set_clip(*r.f.clip, project::SettingGroupId::CLIP_ARP, "arpeggiator/arpMode",
		         deluge::serialization::Value::make_text(std::string{before == ArpMode::OFF ? "arp" : "off"}));
		expect(r.f.clip->arpSettings.mode).not_().to_equal(before);
		expect(undo()).to_be_true();
		expect(r.f.clip->arpSettings.mode).to_equal(before);
	});

	it("undoes a clip's bend range", _ {
		const Rig r;
		ExpressionParamSet* expression = r.f.clip->paramManager.getOrCreateExpressionParamSet();
		expect(expression).not_().to_be_null();
		if (expression == nullptr) {
			return;
		}
		const int32_t before = expression->bendRange(BEND_RANGE_MAIN);
		actionLogger.deleteAllLogs();
		set_clip(*r.f.clip, project::SettingGroupId::CLIP_VALUES, "bendRange",
		         deluge::serialization::Value::make_integer(before == 24 ? 12 : 24));
		expect(expression->bendRange(BEND_RANGE_MAIN)).not_().to_equal(before);
		expect(undo()).to_be_true();
		expect(expression->bendRange(BEND_RANGE_MAIN)).to_equal(before);
	});

	it("undoes a run of colour nudges as one step", _ {
		const Rig r;
		const int16_t before = r.f.clip->colourOffset();
		const std::size_t held = steps();
		auto& writes = *deluge::ports::host_ports().clip_writes;
		for (int n = 0; n < 3; n++) {
			expect(writes.recolour_clip(project::ClipAddress{.clip_id = r.f.clip->id()}, 1)).to_be_true();
		}
		expect(steps()).to_equal(held + 1);
		expect(undo()).to_be_true();
		expect(r.f.clip->colourOffset()).to_equal(before);
	});

	it("undoes a run of a clip view's colour nudges as one step", _ {
		const Rig r;
		const int16_t before = r.f.clip->colourOffset();
		const std::size_t held = steps();
		for (int n = 0; n < 2; n++) {
			deluge::ports::host_ports().clip_edits->shift_colour(project::ClipAddress{.clip_id = r.f.clip->id()}, 1);
		}
		expect(steps()).to_equal(held + 1);
		expect(undo()).to_be_true();
		expect(r.f.clip->colourOffset()).to_equal(before);
	});

	it("undoes a run of the session's colour nudges as one step", _ {
		const Rig r;
		const int16_t before = r.f.clip->colourOffset();
		const std::size_t held = steps();
		for (int n = 0; n < 2; n++) {
			deluge::model::session_model::shift_clip_colour(*r.f.clip, 1);
		}
		expect(steps()).to_equal(held + 1);
		expect(undo()).to_be_true();
		expect(r.f.clip->colourOffset()).to_equal(before);
	});

	it("undoes a rename after the clip's deletion is undone", _ {
		const Rig r;
		const uint32_t id = r.f.clip->id();
		const std::string old_name = r.f.clip->fields().name;
		const auto made = deluge::ports::session_edits().clone_clip(project::ClipAddress{.clip_id = id},
		                                                                      bind::ClipPlace{.row = 1});
		expect(made.has_value()).to_be_true();
		if (!made) {
			return;
		}
		currentSong->setCurrentClip(currentSong->clipForId(made->clip_id)); // the view leaves the clip, which goes
		expect(rename(*r.f.clip, "VERSE")).to_be_true();
		expect(deluge::ports::session_edits().delete_clip(project::ClipAddress{.clip_id = id}).has_value())
		    .to_be_true();
		expect(undo()).to_be_true();
		expect(undo()).to_be_true();
		const Clip* back = currentSong->clipForId(id);
		expect(back).not_().to_be_null();
		if (back != nullptr) {
			expect(back->fields().name).to_equal(old_name);
			expect(back->name).to_equal(old_name);
		}
	});

	it("undoes a setting of a clip that is not current", _ {
		const Rig r;
		const auto made = deluge::ports::session_edits().clone_clip(
		    project::ClipAddress{.clip_id = r.f.clip->id()}, bind::ClipPlace{.row = 1});
		expect(made.has_value()).to_be_true();
		if (!made) {
			return;
		}
		auto* other = static_cast<InstrumentClip*>(currentSong->clipForId(made->clip_id));
		const Clip* current = currentSong->getCurrentClip();
		expect(current).not_().to_equal(static_cast<const Clip*>(other));
		const auto root = deluge::ui::scenes::spec::app_root_kind();
		set_clip(*other, project::SettingGroupId::CLIP, "sequenceDirection",
		         deluge::serialization::Value::make_text(std::string{project::to_string(SequenceDirection::REVERSE)}));
		expect(undo()).to_be_true();
		expect(other->sequenceDirectionMode).to_equal(SequenceDirection::FORWARD);
		expect(currentSong->getCurrentClip()).to_equal(current);
		expect(deluge::ui::scenes::spec::app_root_kind()).to_equal(root);
	});
	it("undoes a clip's section by the step's clip pair", _ {
		const Rig r;
		{
			const project::LaneWriteScope seed{project::LaneWrite::Fresh}; // a section the cycle leaves
			r.f.clip->setSection(3);
		}
		const uint8_t before = r.f.clip->section();
		expect(deluge::ports::host_ports().launch->cycle_clip_section(project::ClipAddress{.clip_id = r.f.clip->id()}))
		    .to_be_true();
		expect(r.f.clip->section()).not_().to_equal(before);
		expect(clip_pairs_count(actionLogger.firstAction[BEFORE])).to_equal(1UZ);
		expect(undo()).to_be_true();
		expect(r.f.clip->section()).to_equal(before);
	});

	it("joins a run of section turns into one step", _ {
		const Rig r;
		{
			const project::LaneWriteScope seed{project::LaneWrite::Fresh}; // a section the cycle leaves
			r.f.clip->setSection(3);
		}
		const uint8_t before = r.f.clip->section();
		const std::size_t held = steps();
		for (int n = 0; n < 3; n++) {
			(void)deluge::ports::host_ports().launch->cycle_clip_section(project::ClipAddress{.clip_id = r.f.clip->id()});
		}
		expect(steps()).to_equal(held + 1);
		expect(clip_pairs_count(actionLogger.firstAction[BEFORE])).to_equal(1UZ);
		expect(undo()).to_be_true();
		expect(r.f.clip->section()).to_equal(before);
	});

	it("undoes a clip's launch style by the step's clip pair", _ {
		const Rig r;
		const LaunchStyle before = r.f.clip->launchStyle();
		const LaunchStyle style = before == LaunchStyle::FILL ? LaunchStyle::ONCE : LaunchStyle::FILL;
		deluge::ports::host_ports().launch->set_launch_style(project::ClipAddress{.clip_id = r.f.clip->id()}, style);
		expect(r.f.clip->launchStyle()).to_equal(style);
		expect(clip_pairs_count(actionLogger.firstAction[BEFORE])).to_equal(1UZ);
		expect(undo()).to_be_true();
		expect(r.f.clip->launchStyle()).to_equal(before);
	});

	it("undoes a multiply's length and direction by the clip pair", _ {
		const Rig r;
		const int32_t length = r.f.clip->loopLength();
		r.f.clip->sequenceDirectionMode = SequenceDirection::PINGPONG;
		{
			const project::LaneWriteScope seed{project::LaneWrite::Fresh}; // the spec's seed
			r.f.clip->setSequenceDirectionModeRaw(SequenceDirection::PINGPONG);
		}
		actionLogger.deleteAllLogs();
		deluge::edits::Context ctx{*r.f.song, r.f.song->project};
		deluge::edits::MultiplyClip multiply{{r.f.clip->id()}};
		expect(deluge::edits::apply(ctx, multiply,
		                            deluge::edits::StepOpening{.type = ActionType::CLIP_MULTIPLY,
		                                                       .addition = ActionAddition::NOT_ALLOWED}))
		    .to_equal(Error::NONE);
		expect(r.f.clip->loopLength()).to_equal(length * 2);
		expect(clip_pairs_count(actionLogger.firstAction[BEFORE])).to_equal(1UZ);
		expect(undo()).to_be_true();
		expect(r.f.clip->loopLength()).to_equal(length);
		expect(r.f.clip->sequenceDirectionMode).to_equal(SequenceDirection::PINGPONG);
	});

	it("undoes a scale change's clip colour offsets by the clip pairs", _ {
		ne::Rig rig{ne::SongKind::SYNTH};
		ic::configure(rig, ic::SongKind::SCALE_ACCIDENTALS, false);
		deluge::app::change_root(deluge::ui::scenes::root_kind::kSession);
		actionLogger.deleteAllLogs();
		auto& clip = *static_cast<InstrumentClip*>(currentSong->getCurrentClip());
		const int16_t before = clip.colourOffset();
		expect(deluge::edits::change_scale(*currentSong, deluge::edits::scale::Transpose{.amount = 3, .chromatic = true}))
		    .to_equal(Error::NONE);
		expect(clip.colourOffset()).not_().to_equal(before);
		expect(clip_pairs_count(actionLogger.firstAction[BEFORE])).to_equal(1UZ);
		expect(undo()).to_be_true();
		expect(clip.colourOffset()).to_equal(before);
		actionLogger.deleteAllLogs();
		deluge::app::take_down_uis();
	});

	it("undoes an audio take's rename by the clip pair", _ {
		spec::AudioSongFixture f = spec::make_audio_clip_song();
		Song* const saved = currentSong;
		spec::make_current(f.song);
		actionLogger.deleteAllLogs();
		const bool allowed = actionLogger.steps_allowed();
		actionLogger.set_steps_allowed(true);
		const std::string old_name = f.clip->fields().name;
		Action* step = actionLogger.getNewAction(ActionType::RECORD, ActionAddition::NOT_ALLOWED);
		expect(step).not_().to_be_null();
		if (step != nullptr) {
			deluge::edits::record_sample_writes(*step, *f.song, *f.clip, "TAKE1", [] {});
			actionLogger.closeAction(ActionType::RECORD);
			expect(f.clip->name).to_equal(std::string{"TAKE1"});
			expect(clip_pairs_count(actionLogger.firstAction[BEFORE])).to_equal(1UZ);
			expect(undo()).to_be_true();
			expect(f.clip->name).to_equal(old_name);
		}
		actionLogger.deleteAllLogs();
		actionLogger.set_steps_allowed(allowed);
		spec::make_current(saved);
	});
});
// clang-format on

DELUGE_SPEC(clip_fields_undo_spec, clip_fields_undo)
