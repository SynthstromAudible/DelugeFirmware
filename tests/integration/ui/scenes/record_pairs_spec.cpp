/// @file
/// @brief A step holds the owner records its edits replace, as pairs of versions, and undoes them part by part.

#include "app/hosts.h"
#include "definitions_cxx.hpp"
#include "effects/plugin.h"
#include "effects/words.h"
#include "instruments/classic/state_access.h"
#include "io/midi/mapping_index.h"
#include "io/midi/mapping_index_stale.h"
#include "io/midi/midi_device_manager.h"
#include "model/action/action.h"
#include "model/action/action_logger.h"
#include "model/consequence/consequence.h"
#include "model/consequence/consequence_edit.h"
#include "model/edits/edit.h"
#include "model/edits/edit_cable.h"
#include "model/edits/instance_edits.h"
#include "model/edits/kit_row_edits.h"
#include "model/edits/record_pairs.h"
#include "model/edits/recording.h"
#include "model/edits/reversible_edit.h"
#include "model/edits/write_recorder.h"
#include "model/fx/effects_owner.h"
#include "model/instrument/cv_instrument.h"
#include "model/instrument/kit.h"
#include "model/instrument/midi_instrument.h"
#include "model/project_bridge/arp_bridge.h"
#include "model/project_bridge/controls_bridge.h"
#include "model/project_bridge/param_held.h"
#include "model/song/song.h"
#include "model/topology/track_table.h"
#include "modulation/action/action_type.h"
#include "modulation/knob_target.h"
#include "modulation/params/param.h"
#include "plugin/types/param.h"
#include "processing/audio_output.h"
#include "processing/sound/sound_drum.h"
#include "processing/sound/sound_instrument.h"
#include "project/backed_params.h"
#include "project/baselines.h"
#include "project/capture_stores.h"
#include "project/captured_versions.h"
#include "project/controller_mapping.h"
#include "project/cv_mode.h"
#include "project/fx_chain.h"
#include "project/instrument_slot.h"
#include "project/lane_write_scope.h"
#include "project/mapping_table.h"
#include "project/midi_command.h"
#include "project/param_address.h"
#include "project/parts.h"
#include "project/shared.h"
#include "project/topology/ids.h"
#include "project/topology/topology.h"
#include "storage/storage_manager.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <functional>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "support/midi_live_group.h"
#include "support/song_fixture.h"

#include "ui/scenes/root_kinds.h"

#include "cppspec.hpp"
#include "support/matchers/value_matchers.h"
#include "support/spec_main.h"

import deluge.instruments.classic.patch;
import deluge.project.transaction;

namespace spec = deluge::ui::scenes::spec;
namespace params = deluge::modulation::params;
using deluge::project::LaneWrite;
using deluge::project::LaneWriteScope;

namespace {

/// A model-only output record beside the fixture's instrument.
constexpr uint32_t kOther = 9001;

/// @brief Renames outputs; its undo is the versions of the records it writes.
class Rename final : public deluge::edits::ReversibleEdit {
public:
	explicit Rename(std::vector<std::pair<uint32_t, std::string>> names) : names_{std::move(names)} {}
	std::expected<deluge::edits::Inverse, Error> apply(deluge::edits::Context& ctx) override {
		for (const auto& [id, name] : names_) {
			ctx.model.output_structure.write(id, deluge::edits::sink<deluge::project::OutputRecords>(ctx.model))
			    ->identity.write()
			    .name = name;
		}
		return deluge::edits::Inverse{};
	}
	[[nodiscard]] bool versioned() const noexcept override { return true; }
	[[nodiscard]] std::size_t memory_bytes() const noexcept override { return sizeof(*this); }

private:
	std::vector<std::pair<uint32_t, std::string>> names_;
};

/// @brief Runs a write; its undo is the versions of the records it writes.
class Run final : public deluge::edits::ReversibleEdit {
public:
	explicit Run(std::function<void(deluge::edits::Context&)> write) : write_{std::move(write)} {}
	std::expected<deluge::edits::Inverse, Error> apply(deluge::edits::Context& ctx) override {
		write_(ctx);
		return deluge::edits::Inverse{};
	}
	[[nodiscard]] bool versioned() const noexcept override { return true; }
	[[nodiscard]] std::size_t memory_bytes() const noexcept override { return sizeof(*this); }

private:
	std::function<void(deluge::edits::Context&)> write_;
};

/// @brief Renames an output, as a plain edit: an edit an apply applies inside its own.
class RenameEdit final : public deluge::edits::Edit {
public:
	RenameEdit(uint32_t id, std::string name) : id_{id}, name_{std::move(name)} {}
	Error apply(deluge::edits::Context& ctx) override {
		ctx.model.output_structure.write(id_, deluge::edits::sink<deluge::project::OutputRecords>(ctx.model))
		    ->identity.write()
		    .name = name_;
		return Error::NONE;
	}

private:
	uint32_t id_;
	std::string name_;
};

/// @brief Keeps the transaction its apply runs in.
class SeeTransaction final : public deluge::edits::Edit {
public:
	Error apply(deluge::edits::Context& ctx) override {
		seen = ctx.transaction;
		return Error::NONE;
	}
	deluge::project::Transaction* seen = nullptr;
};

/// @brief Changes nothing, its inverse another: a record of the step between two renames.
class Touch final : public deluge::edits::ReversibleEdit {
public:
	std::expected<deluge::edits::Inverse, Error> apply(deluge::edits::Context& /*ctx*/) override {
		return deluge::edits::make_inverse<Touch>();
	}
	[[nodiscard]] std::size_t memory_bytes() const noexcept override { return sizeof(*this); }
};

/// @return A synth named @p name in SYNTHS, edited by the user (it stays parked when no step holds it), its params
///         held, on no list.
SoundInstrument* make_edited_synth(const char* name) {
	ParamManagerForTimeline params;
	auto* synth = static_cast<SoundInstrument*>(StorageManager::createNewInstrument(OutputType::SYNTH, &params));
	synth->dirPath = "SYNTHS";
	synth->name = name;
	synth->setupAsDefaultSynth(&params);
	synth->editedByUser = true;
	deluge::bridge::hold_params(synth, nullptr, &params, true);
	return synth;
}

/// A view as the root UI for the leg's life: an undo step opens only with a view as the current UI.
struct ViewUp {
	ViewUp() { deluge::app::change_root(deluge::ui::scenes::root_kind::kSession); }
	~ViewUp() { deluge::app::take_down_uis(); }
	ViewUp(const ViewUp&) = delete;
	ViewUp& operator=(const ViewUp&) = delete;
	ViewUp(ViewUp&&) = delete;
	ViewUp& operator=(ViewUp&&) = delete;
};

bool undo() {
	return actionLogger.revert(BEFORE, false, false);
}

bool redo() {
	return actionLogger.revert(AFTER, false, false);
}

/// @return @p id's name in @p song's model.
std::string name_of(Song& song, uint32_t id) {
	return song.project.output_structure.find(id)->identity->name;
}

/// @brief Sets @p id's name under @p kind, as no step records it.
void name_under(Song& song, LaneWrite kind, uint32_t id, const std::string& name) {
	const LaneWriteScope scope{kind};
	song.project.output_structure.write(id, deluge::edits::sink<deluge::project::OutputRecords>(song.project))
	    ->identity.write()
	    .name = name;
}

/// @brief Applies @p edit in a step of its own; the step it opened, in @p step.
Error in_new_step(Song& song, deluge::edits::ReversibleEdit& edit, Action** step = nullptr) {
	deluge::edits::Context ctx{song, song.project};
	return deluge::edits::apply(
	    ctx, edit, deluge::edits::StepOpening{.type = ActionType::MISC, .addition = ActionAddition::NOT_ALLOWED}, step);
}

/// @brief Applies @p edit into @p step.
Error in_step(Song& song, deluge::edits::ReversibleEdit& edit, Action* step) {
	deluge::edits::Context ctx{song, song.project};
	return deluge::edits::apply(ctx, edit, step);
}

/// @return How many records @p step holds.
int records_in(const Action* step) {
	int n = 0;
	for (const Consequence* c = step != nullptr ? step->firstConsequence : nullptr; c != nullptr; c = c->next) {
		++n;
	}
	return n;
}

/// @return The keys of store @p S the record pairs of @p step hold.
template <class S>
std::vector<typename S::Key> keys_in(const Action* step) {
	std::vector<typename S::Key> keys;
	for (const Consequence* c = step != nullptr ? step->firstConsequence : nullptr; c != nullptr; c = c->next) {
		if (c->type != Consequence::CONSEQUENCE_EDIT) {
			continue;
		}
		const auto* pairs =
		    dynamic_cast<const deluge::edits::RecordPairs*>(static_cast<const ConsequenceEdit*>(c)->inverse());
		for (const auto& pair : pairs != nullptr ? pairs->pairs().of<S>() : deluge::project::PairsOf<S>{}) {
			keys.push_back(pair.key);
		}
	}
	return keys;
}

/// @return How many steps the history holds to undo.
int steps_held() {
	int n = 0;
	for (const Action* a = actionLogger.firstAction[BEFORE]; a != nullptr; a = a->nextAction) {
		++n;
	}
	return n;
}

/// One engine copy of an output record's part: a write that changes the copy and the record, and the copy as read.
struct CopyRow {
	const char* part;
	std::function<void(Output&)> write;
	std::function<std::string(Output&)> read;
};

/// @brief For each row of @p rows: writes it under Runtime, puts the output record's version before back as an undo
///        does, and reads the engine's copy. @return The rows whose copy did not go back, by name.
std::vector<std::string> copies_not_restored(Song& song, Output& output, const std::vector<CopyRow>& rows) {
	std::vector<std::string> missed;
	const uint32_t id = *output.id();
	for (const CopyRow& row : rows) {
		const std::string was = row.read(output);
		deluge::project::Shared<deluge::project::DocOutput> before = song.project.output_structure.version(id);
		{
			const LaneWriteScope scope{LaneWrite::Runtime};
			row.write(output);
		}
		deluge::project::CapturedVersions pairs;
		pairs.of<deluge::project::OutputRecords>().push_back(
		    {.key = id, .before = std::move(before), .after = song.project.output_structure.version(id)});
		deluge::edits::RecordPairs undo_of{std::move(pairs)};
		deluge::edits::Context ctx{song, song.project};
		const LaneWriteScope scope{LaneWrite::Runtime};
		if (!undo_of.apply(ctx).has_value() || row.read(output) != was) {
			missed.emplace_back(row.part);
		}
	}
	return missed;
}

std::string str(int64_t v) {
	return std::to_string(v);
}

/// The copies every output keeps of its record.
std::vector<CopyRow> output_rows() {
	return {
	    {"identity.name", [](Output& o) { o.setName("other"); }, [](Output& o) { return o.name; }},
	    {"identity.colour", [](Output& o) { o.setColour(static_cast<int16_t>(o.colour + 7)); },
		 [](Output& o) { return str(o.colour); }},
	    {"arrangement.muted", [](Output& o) { o.setMutedInArrangement(!o.mutedInArrangementMode); },
		 [](Output& o) { return str(o.mutedInArrangementMode); }},
	    {"arrangement.soloing", [](Output& o) { o.setSoloingInArrangement(!o.soloingInArrangementMode); },
		 [](Output& o) { return str(o.soloingInArrangementMode); }},
	    {"arrangement.armed", [](Output& o) { o.setArmedForRecording(!o.armedForRecording); },
		 [](Output& o) { return str(o.armedForRecording); }},
	    {"mod_knob_mode", [](Output& o) { o.setModKnobMode(static_cast<uint8_t>((o.modKnobMode + 1) % 8)); },
		 [](Output& o) { return str(o.modKnobMode); }},
	};
}

/// The copies an instrument keeps besides an output's.
std::vector<CopyRow> instrument_rows() {
	std::vector<CopyRow> rows = output_rows();
	rows.push_back({"identity.dir_path", [](Output& o) { static_cast<Instrument&>(o).setDirPath("SYNTHS/ELSE"); },
	                [](Output& o) { return static_cast<Instrument&>(o).dirPath; }});
	rows.push_back({"identity.default_velocity",
	                [](Output& o) {
		                auto& i = static_cast<Instrument&>(o);
		                i.setDefaultVelocity(static_cast<uint8_t>(i.defaultVelocity == 50 ? 51 : 50));
	                },
	                [](Output& o) { return str(static_cast<Instrument&>(o).defaultVelocity); }});
	return rows;
}

} // namespace

// clang-format off
describe record_pairs("a step's owner records as pairs of versions", ${
	it("undoes and redoes an output record's change by its versions", _ {
		spec::SongFixture f = spec::make_synth_song();
		const ViewUp view;
		actionLogger.deleteAllLogs();
		const uint32_t id = *f.instrument->id();
		const std::string was = name_of(*f.song, id);
		Rename rename{{{id, "renamed"}}};
		expect(in_new_step(*f.song, rename)).to_equal(Error::NONE);
		expect(undo()).to_equal(true);
		expect(name_of(*f.song, id)).to_equal(was);
		expect(redo()).to_equal(true);
		expect(name_of(*f.song, id)).to_equal(std::string{"renamed"});
	});

	it("an undo keeps a part changed since by a write no step recorded", _ {
		spec::SongFixture f = spec::make_synth_song();
		const ViewUp view;
		actionLogger.deleteAllLogs();
		const uint32_t id = *f.instrument->id();
		const std::string was = name_of(*f.song, id);
		Rename rename{{{id, "renamed"}}};
		expect(in_new_step(*f.song, rename)).to_equal(Error::NONE);
		{
			const LaneWriteScope scope{LaneWrite::Runtime};
			f.song->project.output_structure.write(id, deluge::edits::sink<deluge::project::OutputRecords>(f.song->project))->arrangement.write().muted_in_arrangement = true;
		}
		expect(undo()).to_equal(true);
		const deluge::project::DocOutput& now = *f.song->project.output_structure.find(id);
		expect(std::pair{now.identity->name, now.arrangement->muted_in_arrangement}).to_equal(std::pair{was, true});
	});

	it("refuses where a part the step changed has changed since", _ {
		spec::SongFixture f = spec::make_synth_song();
		const ViewUp view;
		actionLogger.deleteAllLogs();
		const uint32_t id = *f.instrument->id();
		Rename rename{{{id, "renamed"}}};
		Action* step = nullptr;
		expect(in_new_step(*f.song, rename, &step)).to_equal(Error::NONE);
		name_under(*f.song, LaneWrite::Runtime, id, "since");
		expect(undo()).to_equal(false);
		expect(static_cast<const void*>(actionLogger.firstAction[BEFORE])).to_equal(static_cast<const void*>(step));
		expect(name_of(*f.song, id)).to_equal(std::string{"since"});
	});

	it("a refused step changes nothing", _ {
		spec::SongFixture f = spec::make_synth_song();
		const ViewUp view;
		actionLogger.deleteAllLogs();
		const uint32_t id = *f.instrument->id();
		name_under(*f.song, LaneWrite::Fresh, kOther, "other");
		Rename rename{{{id, "first"}, {kOther, "second"}}};
		expect(in_new_step(*f.song, rename)).to_equal(Error::NONE);
		name_under(*f.song, LaneWrite::Runtime, kOther, "since");
		expect(undo()).to_equal(false);
		expect(std::pair{name_of(*f.song, id), name_of(*f.song, kOther)})
		    .to_equal(std::pair{std::string{"first"}, std::string{"since"}});
	});

	it("a step's pre-check judges a record by what its newer records leave", _ {
		spec::SongFixture f = spec::make_synth_song();
		const ViewUp view;
		actionLogger.deleteAllLogs();
		const uint32_t id = *f.instrument->id();
		const std::string was = name_of(*f.song, id);
		Rename first{{{id, "one"}}};
		Touch between;
		Rename second{{{id, "two"}}};
		Action* step = nullptr;
		expect(in_new_step(*f.song, first, &step)).to_equal(Error::NONE);
		expect(in_step(*f.song, between, step)).to_equal(Error::NONE);
		expect(in_step(*f.song, second, step)).to_equal(Error::NONE);
		expect(records_in(step)).to_equal(3);
		expect(undo()).to_equal(true);
		expect(name_of(*f.song, id)).to_equal(was);
	});

	it("notes a nested edit's writes into the outer step", _ {
		spec::SongFixture f = spec::make_synth_song();
		const ViewUp view;
		actionLogger.deleteAllLogs();
		const uint32_t id = *f.instrument->id();
		Run outer{[&](deluge::edits::Context& ctx) {
			RenameEdit rename{id, "nested"};
			(void)deluge::edits::apply(ctx, rename);
		}};
		expect(in_new_step(*f.song, outer)).to_equal(Error::NONE);
		expect(steps_held()).to_equal(1);
		expect(keys_in<deluge::project::OutputRecords>(actionLogger.firstAction[BEFORE]))
		    .to_equal(std::vector<uint32_t>{id});
	});

	it("notes a structure write's param managers past the edit's shield", _ {
		spec::SongFixture f = spec::make_synth_song();
		const ViewUp view;
		actionLogger.deleteAllLogs();
		const deluge::project::ParamAddress owner{.owner = deluge::project::OwnerId::instrument(*f.instrument->id()),
		                                          .clip_id = f.clip->id()};
		Run outer{[&](deluge::edits::Context& ctx) {
			const deluge::edits::ParamStoresShield sets{ctx.model};
			(void)deluge::edits::cableDepthLaneForEdit(
			    ctx.song, owner, PatchSource::Random,
			    deluge::instruments::classic::patch::CableTarget::param(
			        static_cast<uint8_t>(params::LOCAL_LPF_FREQ)));
		}};
		expect(in_new_step(*f.song, outer)).to_equal(Error::NONE);
		const auto managers = keys_in<deluge::project::BackedParamRecords>(actionLogger.firstAction[BEFORE]);
		expect(std::ranges::count(managers, deluge::project::BackedParamKey{owner.owner, owner.clip_id}))
		    .to_equal(std::ptrdiff_t{1});
	});

	it("opens a transaction for the apply's life", _ {
		spec::SongFixture f = spec::make_synth_song();
		SeeTransaction see;
		deluge::edits::Context ctx{*f.song, f.song->project};
		expect(deluge::edits::apply(ctx, see)).to_equal(Error::NONE);
		expect(see.seen).not_().to_be_null();
		expect(deluge::edits::recording_open()).to_be_false();
	});

	it("passes no transaction to an edit applied inside a record-nothing scope", _ {
		spec::SongFixture f = spec::make_synth_song();
		SeeTransaction see;
		deluge::project::Transaction outer{f.song->project};
		const deluge::edits::RecordInto into{outer};
		const deluge::edits::RecordNothing nothing{f.song->project};
		deluge::edits::Context ctx{*f.song, f.song->project};
		expect(deluge::edits::apply(ctx, see)).to_equal(Error::NONE);
		expect(see.seen).to_be_null();
	});

	it("an edit with no step holds nothing", _ {
		spec::SongFixture f = spec::make_synth_song();
		const ViewUp view;
		actionLogger.deleteAllLogs();
		const uint32_t id = *f.instrument->id();
		Rename rename{{{id, "renamed"}}};
		deluge::edits::Context ctx{*f.song, f.song->project};
		expect(deluge::edits::apply(ctx, rename, nullptr)).to_equal(Error::NONE);
		expect(actionLogger.firstAction[BEFORE]).to_be_null();
		expect(name_of(*f.song, id)).to_equal(std::string{"renamed"});
	});

	it("a merged run keeps the oldest version", _ {
		spec::SongFixture f = spec::make_synth_song();
		const ViewUp view;
		actionLogger.deleteAllLogs();
		const uint32_t id = *f.instrument->id();
		const std::string was = name_of(*f.song, id);
		Rename first{{{id, "one"}}};
		Rename second{{{id, "two"}}};
		Action* step = nullptr;
		expect(in_new_step(*f.song, first, &step)).to_equal(Error::NONE);
		expect(in_step(*f.song, second, step)).to_equal(Error::NONE);
		expect(records_in(step)).to_equal(1);
		expect(undo()).to_equal(true);
		expect(name_of(*f.song, id)).to_equal(was);
		expect(redo()).to_equal(true);
		expect(name_of(*f.song, id)).to_equal(std::string{"two"});
	});

	it("an output's restored parts reach the engine", _ {
		spec::SongFixture f = spec::make_midi_song();
		const ViewUp view;
		actionLogger.deleteAllLogs();
		auto& midi = static_cast<MIDIInstrument&>(*f.instrument);
		const int32_t suffix = midi.channelSuffix;
		const int8_t knob = midi.modKnobCCAssignments[0];
		Run run{[&](deluge::edits::Context& /*ctx*/) {
			midi.setChannelSuffix(suffix + 3);
			midi.changeControlNumberForModKnob(1, 0, 0);
		}};
		expect(in_new_step(*f.song, run)).to_equal(Error::NONE);
		expect(std::pair{midi.channelSuffix == suffix, midi.modKnobCCAssignments[0] == knob}).to_equal(std::pair{false, false});
		expect(undo()).to_equal(true);
		expect(std::pair{midi.channelSuffix, static_cast<int32_t>(midi.modKnobCCAssignments[0])})
		    .to_equal(std::pair{suffix, static_cast<int32_t>(knob)});
	});

	it("a restore of a synth's instrument part rebinds its effects", _ {
		spec::SongFixture f = spec::make_synth_song();
		const ViewUp view;
		actionLogger.deleteAllLogs();
		auto& sound = static_cast<Sound&>(static_cast<SoundInstrument&>(*f.instrument));
		const bool ping_pong = sound.effects().delay.ping_pong;
		Run run{[&](deluge::edits::Context& /*ctx*/) {
			deluge::effects::EffectStates next = sound.effects();
			next.delay.ping_pong = !ping_pong;
			sound.setEffects(next);
		}};
		expect(in_new_step(*f.song, run)).to_equal(Error::NONE);
		expect(undo()).to_equal(true);
		const deluge::effects::EffectStates& held = deluge::instruments::classic::sound_effects(sound.state());
		expect(static_cast<const void*>(&sound.effects())).to_equal(static_cast<const void*>(&held));
		expect(sound.effects().delay.ping_pong).to_equal(ping_pong);
	});

	it("a chain write behind a step's held record rebinds the effects", _ {
		spec::AudioSongFixture f = spec::make_audio_clip_song();
		const ViewUp view;
		actionLogger.deleteAllLogs();
		const std::optional<deluge::model::EffectsOwner> owner = f.output->effectsOwner();
		expect(owner.has_value()).to_equal(true);
		if (!owner) {
			return;
		}
		expect(owner->view->bound()).not_().to_be_null();
		Rename rename{{{*f.output->id(), "renamed"}}};
		expect(in_new_step(*f.song, rename)).to_equal(Error::NONE); // the step holds the output's record
		{
			// As the view's edit writes, with no step of its own: its record folds into the newest step
			deluge::project::Transaction transaction{f.song->project};
			const deluge::edits::RecordInto recording{transaction};
			{
				const deluge::project::LaneWriteScope scope{deluge::project::LaneWrite::Edit};
				deluge::model::setChainView(*owner, deluge::effects::ModFxParam::Feedback,
				                            deluge::effects::FilterType::Hpf);
			}
			deluge::edits::fold_into_newest(*f.song, transaction.take());
		}
		const deluge::project::FxChain* live = owner->view->bound();
		expect(live).not_().to_be_null();
		if (live == nullptr) {
			return;
		}
		expect(static_cast<const void*>(&owner->effects()))
		    .to_equal(static_cast<const void*>(live->effects.as<deluge::effects::DelugeEffects>()));
	});

	it("a restore that leaves the instrument part keeps the binding", _ {
		spec::SongFixture f = spec::make_synth_song();
		const ViewUp view;
		actionLogger.deleteAllLogs();
		auto& sound = static_cast<Sound&>(static_cast<SoundInstrument&>(*f.instrument));
		const void* bound = &sound.effects();
		Rename rename{{{*f.instrument->id(), "renamed"}}};
		expect(in_new_step(*f.song, rename)).to_equal(Error::NONE);
		expect(undo()).to_equal(true);
		expect(static_cast<const void*>(&sound.effects())).to_equal(bound);
	});

	it("undoes a drum record's name and redoes it", _ {
		spec::SongFixture f = spec::make_kit_song();
		const ViewUp view;
		SoundDrum* drum = spec::add_drum<SoundDrum>(f);
		actionLogger.deleteAllLogs();
		const std::string was = drum->name();
		Run run{[&](deluge::edits::Context& ctx) { ctx.model.drum_structure.write(*drum->id(), deluge::edits::sink<deluge::project::DrumRecords>(ctx.model))->identity.write().name = "KICK"; }};
		expect(in_new_step(*f.song, run)).to_equal(Error::NONE);
		expect(undo()).to_equal(true);
		expect(drum->name()).to_equal(was);
		expect(redo()).to_equal(true);
		expect(drum->name()).to_equal(std::string{"KICK"});
	});

	it("takes back a drum's slot and keeps its controls changed since", _ {
		spec::SongFixture f = spec::make_kit_song();
		const ViewUp view;
		SoundDrum* drum = spec::add_drum<SoundDrum>(f);
		actionLogger.deleteAllLogs();
		const uint32_t id = *drum->id();
		const auto slot_was = f.song->project.drum_structure.find(id)->instrument.version();
		Run run{[&](deluge::edits::Context& ctx) { ctx.model.drum_structure.write(id, deluge::edits::sink<deluge::project::DrumRecords>(ctx.model))->instrument.write()->tick_magnitude += 1; }};
		expect(in_new_step(*f.song, run)).to_equal(Error::NONE);
		{
			const LaneWriteScope scope{LaneWrite::Runtime};
			f.song->project.drum_structure.write(id, deluge::edits::sink<deluge::project::DrumRecords>(f.song->project))->controls.write().push_back(deluge::project::ControllerMapping{});
		}
		const std::size_t controls = f.song->project.drum_structure.find(id)->controls->size();
		expect(undo()).to_equal(true);
		const deluge::project::DocDrum& now = *f.song->project.drum_structure.find(id);
		expect(std::pair{now.instrument.version().get(), now.controls->size()}).to_equal(std::pair{slot_was.get(), controls});
	});

	it("refuses a drum pair whose drum is gone and unheld", _ {
		spec::SongFixture f = spec::make_kit_song();
		constexpr uint32_t kNoDrum = 4242; // a record no kit's drum and no kept drum is there for
		const auto named = [&](const char* name) {
			const LaneWriteScope scope{LaneWrite::Fresh};
			f.song->project.drum_structure.write(kNoDrum, deluge::edits::sink<deluge::project::DrumRecords>(f.song->project))->identity.write().name = name;
			return f.song->project.drum_structure.version(kNoDrum);
		};
		const auto before = named("A");
		const auto after = named("B");
		deluge::project::CapturedVersions pairs;
		pairs.of<deluge::project::DrumRecords>().push_back({.key = kNoDrum, .before = before, .after = after});
		const deluge::edits::RecordPairs undo_of{std::move(pairs)};
		deluge::edits::Context ctx{*f.song, f.song->project};
		expect(undo_of.refusal(ctx)).not_().to_equal(Error::NONE);
	});

	it("undoes the master chain", _ {
		spec::SongFixture f = spec::make_synth_song();
		const ViewUp view;
		actionLogger.deleteAllLogs();
		const uint8_t was = f.song->project.master_effects.get()->filter_type;
		Run run{[&](deluge::edits::Context& ctx) { ctx.model.master_effects.write(deluge::edits::sink<deluge::project::MasterChainRecord>(ctx.model))->filter_type = static_cast<uint8_t>(was + 1); }};
		expect(in_new_step(*f.song, run)).to_equal(Error::NONE);
		expect(undo()).to_equal(true);
		expect(f.song->project.master_effects.get()->filter_type).to_equal(was);
	});

	it("undoes the mapping table", _ {
		spec::SongFixture f = spec::make_synth_song();
		const ViewUp view;
		actionLogger.deleteAllLogs();
		const std::size_t was = f.song->project.mappings.entries().size();
		Run run{[&](deluge::edits::Context& ctx) { (void)ctx.model.mappings.learn(deluge::project::Mapping{}, deluge::edits::sink<deluge::project::MappingRecords>(ctx.model)); }};
		expect(in_new_step(*f.song, run)).to_equal(Error::NONE);
		expect(f.song->project.mappings.entries().size()).to_equal(was + 1);
		expect(undo()).to_equal(true);
		expect(f.song->project.mappings.entries().size()).to_equal(was);
		expect(redo()).to_equal(true);
		expect(f.song->project.mappings.entries().size()).to_equal(was + 1);
	});

	it("an undo of a kit row's effect setting reaches the render's copy", _ {
		spec::SongFixture f = spec::make_kit_song();
		const ViewUp view;
		SoundDrum* drum = spec::add_drum<SoundDrum>(f);
		actionLogger.deleteAllLogs();
		const deluge::model::EffectsOwner owner = *drum->effectsOwner();
		const bool was = owner.effects().delay.ping_pong;
		Run run{[&](deluge::edits::Context&) {
			{ // the slot's record written as an edit writes it, with no consequence of its own
				const Sound::RecordWriter record = drum->writeRecord();
				deluge::instruments::classic::sound_effects(record.state()).delay.ping_pong = !was;
			}
			deluge::model::projectEffects(owner);
		}};
		expect(in_new_step(*f.song, run)).to_equal(Error::NONE);
		expect(owner.binding->renderEffects().delay.ping_pong).to_equal(!was, "the render's copy after the step");
		expect(undo()).to_equal(true);
		expect(owner.effects().delay.ping_pong).to_equal(was, "the record after the undo");
		expect(owner.binding->renderEffects().delay.ping_pong).to_equal(was, "the render's copy after the undo");
	});

	it("an undo of a sample's ranges re-derives them", _ {
		spec::SongFixture f = spec::make_kit_song();
		const ViewUp view;
		SoundDrum* drum = spec::add_drum<SoundDrum>(f);
		actionLogger.deleteAllLogs();
		using deluge::instruments::classic::SourceId;
		const std::size_t was = deluge::instruments::classic::source_ranges(drum->state(), SourceId::A).size();
		Run run{[&](deluge::edits::Context&) { (void)drum->getOrCreateFirstRange(0); }};
		expect(in_new_step(*f.song, run)).to_equal(Error::NONE);
		expect(drum->sourceResources[0].heldRanges().size()).to_equal(was + 1, "the engine's ranges after the step");
		expect(undo()).to_equal(true);
		expect(deluge::instruments::classic::source_ranges(drum->state(), SourceId::A).size())
		    .to_equal(was, "the record's ranges after the undo");
		expect(drum->sourceResources[0].heldRanges().size()).to_equal(was, "the engine's ranges after the undo");
	});

	it("an undo of the master chain reaches the render's copy", _ {
		spec::SongFixture f = spec::make_synth_song();
		const ViewUp view;
		actionLogger.deleteAllLogs();
		const deluge::model::EffectsOwner owner = *f.song->live.master_channel.effectsOwner();
		const bool was = owner.effects().delay.ping_pong;
		Run run{[&](deluge::edits::Context&) {
			deluge::effects::EffectStates next = owner.effects();
			next.delay.ping_pong = !was;
			deluge::model::storeEffects(owner, next);
		}};
		expect(in_new_step(*f.song, run)).to_equal(Error::NONE);
		expect(owner.binding->renderEffects().delay.ping_pong).to_equal(!was, "the render's copy after the step");
		expect(undo()).to_equal(true);
		expect(owner.effects().delay.ping_pong).to_equal(was, "the record after the undo");
		expect(owner.binding->renderEffects().delay.ping_pong).to_equal(was, "the render's copy after the undo");
	});

	it("a learned knob drives its old target after the table's undo", _ {
		spec::SongFixture f = spec::make_synth_song();
		spec::make_current(f.song);
		const ViewUp view;
		actionLogger.deleteAllLogs();
		const deluge::project::OwnerParamTarget volume{
		    {deluge::project::ControlsAddress::Kind::OUTPUT, *f.instrument->id()},
		    deluge::project::engine_target(
		        deluge::bridge::controlTargetOf(deluge::modulation::knobParam(params::LOCAL_VOLUME),
		                                        params::Kind::UnpatchedSound)
		            .id.value)};
		const deluge::midi::GroupRef din = deluge::test::group_of(MIDIDeviceManager::dinMIDIPorts);
		const auto refresh = [] {
			const deluge::project::LaneWriteScope seed{deluge::project::LaneWrite::Fresh}; // the spec's seed
			deluge::midi::refreshMappingIndex();
		};
		{
			const deluge::project::LaneWriteScope seed{deluge::project::LaneWrite::Fresh}; // the spec's seed
			(void)f.song->project.mappings.learn(deluge::project::Mapping{
			    .source = deluge::project::MidiCommand{.channel_or_zone = 0, .note_or_cc = 21}, .target = volume}, deluge::edits::sink<deluge::project::MappingRecords>(f.song->project));
			deluge::markMappingIndexStale();
		}
		refresh();
		expect(deluge::midi::mappingIndex().anyKnob(din, 0, 21)).to_be_true("the knob before the step");
		Run run{[&](deluge::edits::Context& ctx) { (void)ctx.model.mappings.unlearn(volume, deluge::edits::sink<deluge::project::MappingRecords>(ctx.model)); }};
		expect(in_new_step(*f.song, run)).to_equal(Error::NONE);
		deluge::markMappingIndexStale(); // as the unlearn's own writer marks it
		refresh();
		expect(deluge::midi::mappingIndex().anyKnob(din, 0, 21)).to_be_false("the knob after the step");
		expect(undo()).to_equal(true);
		refresh();
		expect(deluge::midi::mappingIndex().anyKnob(din, 0, 21)).to_be_true("the knob after the undo");
		spec::make_current(nullptr);
	});

	it("a restored track's kit rows reach the kit", _ {
		spec::SongFixture f = spec::make_kit_song();
		const ViewUp view;
		SoundDrum* drum = spec::add_drum<SoundDrum>(f);
		actionLogger.deleteAllLogs();
		auto& kit = static_cast<Kit&>(*f.instrument);
		const uint32_t id = *drum->id();
		Run run{[&](deluge::edits::Context& ctx) {
			deluge::edits::writes::remove_kit_row(ctx, kit, deluge::project::KitRowId{id});
		}};
		expect(in_new_step(*f.song, run)).to_equal(Error::NONE);
		expect(kit.drumWithId(id)).to_be_null();
		expect(undo()).to_equal(true);
		expect(kit.drumWithId(id)).not_().to_be_null();
	});

	it("every engine copy of an output record is re-read", _ {
		std::vector<std::string> missed;
		{
			spec::SongFixture f = spec::make_synth_song();
			std::vector<CopyRow> rows = instrument_rows();
			{
				// A track whose record holds its arp, as one loaded with one does
				const LaneWriteScope scope{LaneWrite::Fresh};
				auto& s = static_cast<SoundInstrument&>(*f.instrument);
				s.writeDoc()->arp.write() = deluge::bridge::arpRecordOf(s.defaultArpSettings, false);
			}
			rows.push_back({"arp", [](Output& o) {
				auto& s = static_cast<SoundInstrument&>(o);
				s.defaultArpSettings.numOctaves = s.defaultArpSettings.numOctaves == 2 ? 3 : 2;
				s.writeDoc()->arp.write() = deluge::bridge::arpRecordOf(s.defaultArpSettings, false);
			}, [](Output& o) { return str(static_cast<SoundInstrument&>(o).defaultArpSettings.numOctaves); }});
			for (std::string& m : copies_not_restored(*f.song, *f.instrument, rows)) { missed.push_back("synth " + m); }
		}
		{
			spec::SongFixture f = spec::make_midi_song();
			std::vector<CopyRow> rows = instrument_rows();
			auto midi = [](Output& o) -> MIDIInstrument& { return static_cast<MIDIInstrument&>(o); };
			rows.push_back({"device.channel", [=](Output& o) { midi(o).setChannel((midi(o).getChannel() + 1) % 16); },
			                [=](Output& o) { return str(midi(o).getChannel()); }});
			rows.push_back({"device.channel_suffix", [=](Output& o) { midi(o).setChannelSuffix(midi(o).channelSuffix + 2); },
			                [=](Output& o) { return str(midi(o).channelSuffix); }});
			rows.push_back({"device.definition_file", [=](Output& o) { midi(o).setDeviceDefinitionFileName("MIDI/x.json"); },
			                [=](Output& o) { return midi(o).deviceDefinitionFileName; }});
			rows.push_back({"device.collapse_aftertouch", [=](Output& o) { midi(o).setCollapseAftertouch(!midi(o).collapsesAftertouch()); },
			                [=](Output& o) { return str(midi(o).collapsesAftertouch()); }});
			rows.push_back({"device.collapse_mpe", [=](Output& o) { midi(o).setCollapseMPE(!midi(o).collapsesMpe()); },
			                [=](Output& o) { return str(midi(o).collapsesMpe()); }});
			rows.push_back({"device.output_mpe_y", [=](Output& o) { midi(o).setOutputMPEY(static_cast<CCNumber>(midi(o).mpeYCc() == 3 ? 4 : 3)); },
			                [=](Output& o) { return str(static_cast<int32_t>(midi(o).mpeYCc())); }});
			rows.push_back({"device.hide_unlabeled_cc", [=](Output& o) {
				midi(o).hideUnlabeledCC = !midi(o).hideUnlabeledCC;
				midi(o).writeDoc()->device.write().hide_unlabeled_cc = midi(o).hideUnlabeledCC;
			}, [=](Output& o) { return str(midi(o).hideUnlabeledCC); }});
			rows.push_back({"device.cc_labels", [=](Output& o) {
				midi(o).setNameForCC(5, "five");
				midi(o).writeDoc()->device.write().cc_labels[5] = "five";
			}, [=](Output& o) { return std::string{midi(o).getNameFromCC(5)}; }});
			rows.push_back({"mod_knob_ccs", [=](Output& o) { midi(o).changeControlNumberForModKnob(1, 0, 0); },
			                [=](Output& o) { return str(midi(o).modKnobCCAssignments[0]); }});
			for (std::string& m : copies_not_restored(*f.song, *f.instrument, rows)) { missed.push_back("midi " + m); }
		}
		{
			spec::SongFixture f = spec::make_cv_song();
			std::vector<CopyRow> rows = instrument_rows();
			auto cv = [](Output& o) -> CVInstrument& { return static_cast<CVInstrument&>(o); };
			rows.push_back({"device.channel", [=](Output& o) { cv(o).setChannel(cv(o).getChannel() == 1 ? 2 : 1); },
			                [=](Output& o) { return str(cv(o).getChannel()); }});
			rows.push_back({"device.cv2_source", [=](Output& o) {
				cv(o).setCV2Mode(cv(o).getCV2Mode() == deluge::project::CVMode::VELOCITY ? deluge::project::CVMode::AFTERTOUCH
				                                                                        : deluge::project::CVMode::VELOCITY);
			}, [=](Output& o) { return str(static_cast<int32_t>(cv(o).getCV2Mode())); }});
			for (std::string& m : copies_not_restored(*f.song, *f.instrument, rows)) { missed.push_back("cv " + m); }
		}
		{
			spec::AudioSongFixture f = spec::make_audio_clip_song();
			std::vector<CopyRow> rows = output_rows();
			auto audio = [](Output& o) -> AudioOutput& { return static_cast<AudioOutput&>(o); };
			rows.push_back({"audio.mode", [=](Output& o) {
				audio(o).setMode(audio(o).playedMode() == AudioOutputMode::looper ? AudioOutputMode::sampler : AudioOutputMode::looper);
			}, [=](Output& o) { return str(static_cast<int32_t>(audio(o).playedMode())); }});
			rows.push_back({"audio.input_channel", [=](Output& o) {
				audio(o).setInputChannel(audio(o).playedInputChannel() == AudioInputChannel::LEFT ? AudioInputChannel::RIGHT
				                                                                         : AudioInputChannel::LEFT);
			}, [=](Output& o) { return str(static_cast<int32_t>(audio(o).playedInputChannel())); }});
			for (std::string& m : copies_not_restored(*f.song, *f.output, rows)) { missed.push_back("audio " + m); }
		}
		{
			spec::SongFixture f = spec::make_kit_song();
			SoundDrum* first = spec::add_drum<SoundDrum>(f);
			(void)spec::add_drum<SoundDrum>(f);
			std::vector<CopyRow> rows = instrument_rows();
			rows.push_back({"selected_drum", [=](Output& o) {
				auto& kit = static_cast<Kit&>(o);
				kit.select_drum(kit.selected_drum() == first ? nullptr : first);
			}, [](Output& o) { return str(reinterpret_cast<intptr_t>(static_cast<Kit&>(o).selected_drum())); }});
			for (std::string& m : copies_not_restored(*f.song, *f.instrument, rows)) { missed.push_back("kit " + m); }
		}
		expect(missed).to_equal(std::vector<std::string>{});
	});

	it("a save that drops a CC and a route the step changed keeps the undo", _ {
		namespace project = deluge::project;
		spec::SongFixture f = spec::make_synth_song();
		const project::OwnerId owner = project::OwnerId::instrument(*f.instrument->id());
		constexpr uint8_t kCc = 74;
		const deluge::plugin::ParamId route{7};
		project::DocBaselines turned;
		turned.ccs[kCc] = 50;
		turned.routes[route] = {.amount = 50, .polarity = 0};
		project::CapturedVersions versions;
		versions.of<project::BaselineRecords>().push_back({.key = owner,
		                              .before = project::Shared<project::DocBaselines>::make(project::DocBaselines{}),
		                              .after = project::Shared<project::DocBaselines>::make(turned)});
		deluge::edits::RecordPairs pairs{std::move(versions)};
		// The save takes the CC and the route to 0, which it keeps as no entry
		pairs.keep_baselines(owner, turned, project::DocBaselines{});
		{
			const LaneWriteScope scope{LaneWrite::Load};
			f.song->project.baselines.by_owner.restore(owner,
			                                           project::Shared<project::DocBaselines>::make(project::DocBaselines{}), deluge::edits::sink<deluge::project::BaselineRecords>(f.song->project));
		}
		deluge::edits::Context ctx{*f.song, f.song->project};
		expect(pairs.refusal(ctx)).to_equal(Error::NONE);
		{
			const LaneWriteScope scope{LaneWrite::Undo}; // as a step's revert writes
			expect(pairs.apply(ctx).has_value()).to_equal(true);
		}
		expect(std::pair{f.song->project.baselines.cc(owner, kCc), f.song->project.baselines.route(owner, route).amount})
		    .to_equal(std::pair{int32_t{-50}, int32_t{-50}});
	});

	it("the budget counts a copied table's every entry", _ {
		namespace project = deluge::project;
		spec::SongFixture f = spec::make_synth_song();
		const ViewUp view;
		actionLogger.deleteAllLogs();
		const project::OwnerId owner = project::OwnerId::instrument(*f.instrument->id());
		{
			const LaneWriteScope seed{LaneWrite::Load};
			project::DocBaselines table;
			for (uint16_t id = 1; id <= 8; ++id) {
				table.params[deluge::plugin::ParamId{id}] = id;
			}
			f.song->project.baselines.by_owner.restore(owner, project::Shared<project::DocBaselines>::make(table), deluge::edits::sink<deluge::project::BaselineRecords>(f.song->project));
		}
		Touch touch;
		Action* step = nullptr;
		expect(in_new_step(*f.song, touch, &step)).to_equal(Error::NONE);
		const std::size_t held = actionLogger.undo_memory_bytes();
		Run turn{[&](deluge::edits::Context& ctx) {
			ctx.model.baselines.by_owner.write(owner, deluge::edits::sink<deluge::project::BaselineRecords>(ctx.model))->params[deluge::plugin::ParamId{1}] = 100;
		}};
		expect(in_step(*f.song, turn, step)).to_equal(Error::NONE);
		const std::size_t grown = actionLogger.undo_memory_bytes() - held;
		using Entry = decltype(project::DocBaselines::params)::value_type;
		expect(grown).to_equal(sizeof(ConsequenceEdit) + sizeof(deluge::edits::RecordPairs)
		                       + sizeof(project::VersionPair<project::OwnerId, project::DocBaselines>)
		                       + sizeof(project::DocBaselines) + 8 * (sizeof(Entry) + project::kMapNodeBytes));
	});

	it("an instrument part a step shares is held, though its record is the live one's own", _ {
		spec::SongFixture f = spec::make_synth_song();
		const ViewUp view;
		actionLogger.deleteAllLogs();
		const uint32_t id = *f.instrument->id();
		Rename rename{{{id, "renamed"}}};
		expect(in_new_step(*f.song, rename)).to_equal(Error::NONE);
		{
			const LaneWriteScope scope{LaneWrite::Runtime}; // copies the record, the instrument part still shared
			f.song->project.output_structure.write(id, deluge::edits::sink<deluge::project::OutputRecords>(f.song->project))->arrangement.write().muted_in_arrangement = true;
		}
		expect(f.song->project.output_structure.held(id)).to_equal(false);
		expect(f.song->project.slot_held({.kind = deluge::project::SlotAddress::Kind::OUTPUT, .id = id}))
		    .to_equal(true);
	});

	it("holds the output of a track its pairs erase, and its bytes count in the step's", _ {
		namespace project = deluge::project;
		spec::SongFixture f = spec::make_synth_song();
		const ViewUp view;
		actionLogger.deleteAllLogs();
		SoundInstrument* extra = make_edited_synth("SYNT009");
		f.song->addOutput(extra, false);
		const project::TrackId id{*extra->id()};
		Touch touch;
		Action* step = nullptr;
		expect(in_new_step(*f.song, touch, &step)).to_equal(Error::NONE);
		const std::size_t held = actionLogger.undo_memory_bytes();
		Run erase{[&](deluge::edits::Context& ctx) {
			deluge::model::RecordOperation operation{ctx.song}; // the list follows at its end
			ctx.model.topology.remove_track(id, deluge::edits::sink<deluge::project::TrackRecords>(ctx.model), deluge::edits::sink<deluge::project::TrackOrderRecord>(ctx.model));
		}};
		expect(in_step(*f.song, erase, step)).to_equal(Error::NONE);
		expect(f.song->live.parked.find(id)).to_equal(static_cast<Output*>(extra));
		expect(f.song->live.parked.held(*extra)).to_be_true();
		to_be_at_least(expect(actionLogger.undo_memory_bytes() - held), f.song->live.parked.memory_bytes(id));
		expect(undo()).to_equal(true);
		expect(f.song->outputForId(*extra->id())).to_equal(static_cast<Output*>(extra));
	});

	it("refuses a step whose track's output is neither listed nor parked", _ {
		namespace project = deluge::project;
		spec::SongFixture f = spec::make_synth_song();
		const project::TrackId gone{999};
		project::CapturedVersions versions;
		versions.of<project::TrackRecords>().push_back(
		    {.key = gone,
		     .before = project::Shared<project::Track>::make(project::Track{.id = gone, .device = {}, .instances = {}}),
		     .after = {}});
		deluge::edits::RecordPairs pairs{std::move(versions)};
		deluge::edits::Context ctx{*f.song, f.song->project};
		expect(pairs.refusal(ctx)).not_().to_equal(Error::NONE);
		expect(f.song->project.topology.track(gone)).to_be_null();
	});

	it("keeps an output's record when an undo would erase it while the output is parked", _ {
		namespace project = deluge::project;
		spec::SongFixture f = spec::make_synth_song();
		SoundInstrument* extra = make_edited_synth("SYNT010");
		f.song->addOutput(extra, false);
		const uint32_t id = *extra->id();
		f.song->moveInstrumentToHibernationList(extra);
		project::CapturedVersions versions;
		versions.of<project::OutputRecords>().push_back(
		    {.key = id, .before = {}, .after = f.song->project.output_structure.version(id)});
		deluge::edits::RecordPairs pairs{std::move(versions)};
		deluge::edits::Context ctx{*f.song, f.song->project};
		expect(pairs.refusal(ctx)).to_equal(Error::NONE);
		{
			const LaneWriteScope scope{LaneWrite::Undo}; // as a step's revert writes
			expect(pairs.apply(ctx).has_value()).to_equal(true);
		}
		expect(f.song->project.output_structure.find(id)).not_().to_be_null();
	});

	it("the budget counts the changed parts only", _ {
		spec::SongFixture f = spec::make_synth_song();
		const ViewUp view;
		actionLogger.deleteAllLogs();
		const uint32_t id = *f.instrument->id();
		Touch touch;
		Action* step = nullptr;
		expect(in_new_step(*f.song, touch, &step)).to_equal(Error::NONE);
		const std::size_t held = actionLogger.undo_memory_bytes();
		Rename rename{{{id, "renamed"}}};
		expect(in_step(*f.song, rename, step)).to_equal(Error::NONE);
		const std::size_t grown = actionLogger.undo_memory_bytes() - held;
		const std::size_t parts = sizeof(deluge::project::DocOutput) + sizeof(deluge::project::OutputIdentity);
		expect(grown).to_equal(sizeof(ConsequenceEdit) + sizeof(deluge::edits::RecordPairs)
		                       + sizeof(deluge::project::VersionPair<uint32_t, deluge::project::DocOutput>) + parts);
	});
});
// clang-format on

DELUGE_SPEC(record_pairs_spec, record_pairs)
