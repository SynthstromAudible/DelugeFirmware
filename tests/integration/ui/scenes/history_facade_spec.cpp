// The history's API over the action logger: a transaction becomes a step, a run's commits join its step while it is
// the newest, a write with no room for a step folds, is refused or breaks the history, and undo, redo, the heads, a
// visit and the clear go through to the logger.

#include "app/hosts.h"
#include "base/error.h"
#include "definitions_cxx.hpp"
#include "model/action/action.h"
#include "model/action/action_logger.h"
#include "model/action/history.h"
#include "model/action/step_label.h"
#include "model/action/step_views.h"
#include "model/consequence/consequence.h"
#include "model/consequence/consequence_edit.h"
#include "model/edits/commit.h"
#include "model/edits/edit.h"
#include "model/edits/record_pairs.h"
#include "model/edits/reversible_edit.h"
#include "model/edits/track_edits.h"
#include "model/edits/write_recorder.h"
#include "model/song/song.h"
#include "modulation/action/action_type.h"
#include "playback/playback_handler.h"
#include "playback/recording_pass.h"
#include "project/backed_params.h"
#include "project/capture_stores.h"
#include "project/doc_output.h"
#include "project/lane_write_scope.h"
#include "project/param_automation.h"
#include "project/recorder.h"
#include "project/song.h"
#include "project/topology/ids.h"
#include "project/topology/topology.h"
#include "support/song_fixture.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>

#include "ui/scenes/root_kinds.h"

#include "cppspec.hpp"
#include "support/spec_main.h"

import deluge.base.contract;
import deluge.project.transaction;
import deluge.commands.history;
import deluge.instruments.classic.params;

using namespace deluge::ui::scenes;
using deluge::Error;
using deluge::commands::kNoStep;
using deluge::commands::NoStep;
using deluge::commands::Run;
using deluge::commands::StepId;
using deluge::model::history;
using deluge::project::LaneWrite;
using deluge::project::LaneWriteScope;
using deluge::project::OutputRecords;
using deluge::project::Recorder;
using deluge::project::Transaction;

namespace {

/// A clean history with a view the root UI, the pass a fresh one and no UI gates.
void fresh() {
	deluge::app::change_root(deluge::ui::scenes::root_kind::kSession);
	actionLogger.deleteAllLogs();
	actionLogger.reset_budget_for_test();
	actionLogger.set_step_gates(std::nullopt);
	deluge::playback::begin_pass();
}

/// @return The fixture's instrument's output id.
uint32_t output_of(const spec::SongFixture& f) {
	return *f.instrument->id();
}

/// @return The name the fixture's output's record holds.
std::string name_of(const spec::SongFixture& f) {
	return f.song->project.output_structure.find(output_of(f))->identity->name;
}

/// @brief Names the fixture's output @p name, noted into @p tx.
void rename(const spec::SongFixture& f, Transaction& tx, const std::string& name) {
	const LaneWriteScope edit{LaneWrite::Edit};
	deluge::project::Song& model = f.song->project;
	model.output_structure.write(output_of(f), Recorder{tx}.sink<OutputRecords>(model))->identity.write().name = name;
}

/// @return The step a rename to @p name in a transaction of its own commits as, with @p run and @p no_step.
StepId commit_rename(const spec::SongFixture& f, const std::string& name, Run* run = nullptr,
                     NoStep no_step = NoStep::FoldIntoNewest) {
	Transaction tx{f.song->project};
	rename(f, tx, name);
	return history().commit(std::move(tx), run, no_step).value_or(kNoStep);
}

/// Step views that have no room to keep a step: no step opens while installed.
class NoRoomViews final : public deluge::model::StepViews {
public:
	[[nodiscard]] bool opened(uint32_t /*step*/) override { return false; }
	void updated(uint32_t /*step*/) override {}
	void clip_scroll_home(uint32_t /*step*/) override {}
	void clip_y_scroll_before(uint32_t /*step*/, deluge::project::ClipId /*clip*/, int32_t /*y_scroll*/) override {}
	void dropped(uint32_t /*step*/) override {}
	[[nodiscard]] std::size_t memory_bytes(uint32_t /*step*/) const override { return 0; }
	void heads_changed() override {}
	void reverting(const deluge::model::RevertNote& /*note*/) override {}
	void reverted(const deluge::model::RevertNote& /*note*/) override {}
};

/// While alive, no step opens: the views installed keep none.
class NoRoom {
public:
	NoRoom() : outer_{actionLogger.step_views()} { actionLogger.set_step_views(&views_); }
	~NoRoom() { actionLogger.set_step_views(outer_); }
	NoRoom(const NoRoom&) = delete;
	NoRoom& operator=(const NoRoom&) = delete;

private:
	NoRoomViews views_;
	deluge::model::StepViews* outer_;
};

/// A plain Edit naming an output, through the transaction its apply is given.
class RenameOutput final : public deluge::edits::Edit {
public:
	RenameOutput(uint32_t output, std::string name) : output_{output}, name_{std::move(name)} {}
	Error apply(deluge::edits::Context& ctx) override {
		ctx.model.output_structure.write(output_, deluge::edits::sink<OutputRecords>(ctx.model))
		    ->identity.write()
		    .name = name_;
		return Error::NONE;
	}

private:
	uint32_t output_;
	std::string name_;
};

/// A plain Edit naming an output twice: once through the helper, inside its own apply, then itself.
class RenameTwice final : public deluge::edits::Edit {
public:
	RenameTwice(uint32_t output, std::string inner, std::string outer)
	    : inner_{output, std::move(inner)}, outer_{output, std::move(outer)} {}
	Error apply(deluge::edits::Context& ctx) override {
		if (const Error error = deluge::edits::apply(ctx, inner_, deluge::model::StepLabel{.type = ActionType::MISC});
		    error != Error::NONE) {
			return error;
		}
		return outer_.apply(ctx);
	}

private:
	RenameOutput inner_;
	RenameOutput outer_;
};

/// A plain Edit setting the fixture clip's low-pass lane's clip offset, in the backed param store.
class SetLpfOffset final : public deluge::edits::Edit {
public:
	SetLpfOffset(deluge::project::BackedParamKey key, int64_t offset) : key_{key}, offset_{offset} {}
	Error apply(deluge::edits::Context& ctx) override {
		deluge::project::DocAutoParam* lane =
		    ctx.model.backed_params
		        .write(key_.owner, key_.clip_id, deluge::edits::sink<deluge::project::BackedParamRecords>(ctx.model))
		        .findEngineParam(deluge::instruments::classic::params::kLpfFrequency);
		if (lane == nullptr) {
			return Error::BUG;
		}
		lane->clip_offset = offset_;
		return Error::NONE;
	}

private:
	deluge::project::BackedParamKey key_;
	int64_t offset_;
};

/// @return The record pairs of store @p S the newest step holds.
template <class S>
std::size_t newest_pairs_of() {
	if (actionLogger.firstAction[BEFORE] == nullptr) {
		return 0;
	}
	for (Consequence* c = actionLogger.firstAction[BEFORE]->firstConsequence; c != nullptr; c = c->next) {
		if (c->type == Consequence::CONSEQUENCE_EDIT) {
			if (const auto* inverse = static_cast<ConsequenceEdit*>(c)->inverse();
			    inverse != nullptr && inverse->merge_key() == deluge::edits::MergeKey::RECORD_PAIRS) {
				return static_cast<const deluge::edits::RecordPairs*>(inverse)->pairs().of<S>().size();
			}
		}
	}
	return 0;
}

/// @return The track order pairs the newest step's record pairs hold.
std::size_t newest_order_pairs() {
	for (Consequence* c = actionLogger.firstAction[BEFORE]->firstConsequence; c != nullptr; c = c->next) {
		if (c->type == Consequence::CONSEQUENCE_EDIT) {
			if (const auto* inverse = static_cast<ConsequenceEdit*>(c)->inverse();
			    inverse != nullptr && inverse->merge_key() == deluge::edits::MergeKey::RECORD_PAIRS) {
				return static_cast<const deluge::edits::RecordPairs*>(inverse)
				    ->pairs()
				    .of<deluge::project::TrackOrderRecord>()
				    .size();
			}
		}
	}
	return 0;
}

/// @return The song's track ids in its order.
std::vector<uint32_t> track_order() {
	std::vector<uint32_t> out;
	for (const deluge::project::Track& track : currentSong->project.topology.tracks()) {
		out.push_back(std::to_underlying(track.id));
	}
	return out;
}

/// While alive, the arrangement records: no step may open.
class ArrangementRecording {
public:
	ArrangementRecording() : outer_{playbackHandler.recording} {
		playbackHandler.recording = RecordingMode::ARRANGEMENT;
	}
	~ArrangementRecording() { playbackHandler.recording = outer_; }
	ArrangementRecording(const ArrangementRecording&) = delete;
	ArrangementRecording& operator=(const ArrangementRecording&) = delete;

private:
	RecordingMode outer_;
};

constexpr deluge::model::StepLabel kTrackLabel{.type = ActionType::TRACK_EDIT};

} // namespace

// clang-format off
describe history_facade("the history's API over the action logger", ${
	it("commits a transaction as a step of its own", _ {
		spec::SongFixture f = spec::make_synth_song();
		fresh();
		const std::string before = name_of(f);
		const StepId step = commit_rename(f, "renamed");
		expect(history().next_undo()).to_equal(std::optional{step});
		expect(history().undo().value_or(kNoStep)).to_equal(step);
		expect(name_of(f)).to_equal(before);
		fresh();
	});

	it("leaves the redo list alone for an empty transaction", _ {
		spec::SongFixture f = spec::make_synth_song();
		fresh();
		const StepId step = commit_rename(f, "renamed");
		(void)history().undo();
		Transaction empty{f.song->project};
		expect(history().commit(std::move(empty)).value_or(99)).to_equal(kNoStep);
		expect(history().next_redo()).to_equal(std::optional{step});
		fresh();
	});

	it("joins a run's commits into its step while it is the newest", _ {
		spec::SongFixture f = spec::make_synth_song();
		fresh();
		const std::string before = name_of(f);
		Run run = history().begin_run();
		const StepId first = commit_rename(f, "one", &run);
		const StepId second = commit_rename(f, "two", &run);
		expect(second).to_equal(first);
		(void)history().undo();
		expect(name_of(f)).to_equal(before);
		fresh();
	});

	it("opens a new step for a run once another step opened", _ {
		spec::SongFixture f = spec::make_synth_song();
		fresh();
		Run run = history().begin_run();
		const StepId first = commit_rename(f, "one", &run);
		const StepId other = commit_rename(f, "two");
		expect(history().run_step(run)).to_equal(std::optional<StepId>{});
		const StepId third = commit_rename(f, "three", &run);
		expect(third).not_().to_equal(first);
		expect(third).not_().to_equal(other);
		fresh();
	});

	it("closes the run's step when the run ends", _ {
		spec::SongFixture f = spec::make_synth_song();
		fresh();
		Run run = history().begin_run();
		const StepId first = commit_rename(f, "one", &run);
		run.end();
		expect(commit_rename(f, "two", &run)).not_().to_equal(first);
		fresh();
	});

	it("closes the run's step when its handle is dropped", _ {
		spec::SongFixture f = spec::make_synth_song();
		fresh();
		std::optional<Run> run{history().begin_run()};
		const StepId first = commit_rename(f, "one", &*run);
		run.reset();
		Run again = history().begin_run();
		expect(commit_rename(f, "two", &again)).not_().to_equal(first);
		fresh();
	});

	it("opens a new step for a run whose step was undone", _ {
		spec::SongFixture f = spec::make_synth_song();
		fresh();
		Run run = history().begin_run();
		const StepId first = commit_rename(f, "one", &run);
		(void)history().undo();
		const StepId again = commit_rename(f, "two", &run);
		expect(again).not_().to_equal(first);
		expect(history().next_undo()).to_equal(std::optional{again});
		fresh();
	});

	it("closes no step when a run ends after a clear", _ {
		spec::SongFixture f = spec::make_synth_song();
		fresh();
		Run run = history().begin_run();
		(void)commit_rename(f, "one", &run);
		history().clear();
		Run other = history().begin_run();
		const StepId newer = commit_rename(f, "two", &other);
		run.end();
		expect(history().run_step(other)).to_equal(std::optional{newer});
		fresh();
	});

	it("opens a new step for a run the UI's joinable veto refuses", _ {
		spec::SongFixture f = spec::make_synth_song();
		fresh();
		Run run = history().begin_run();
		const StepId first = commit_rename(f, "one", &run);
		actionLogger.set_step_gates(ActionLogger::StepGates{.joinable = first + 1000, .revertible = {}});
		const StepId second = commit_rename(f, "two", &run);
		expect(second).not_().to_equal(first);
		fresh();
	});

	it("records a records-behind run behind a later pass's RECORD step", _ {
		spec::SongFixture f = spec::make_synth_song();
		fresh();
		Run take = history().begin_run(true);
		const StepId first = commit_rename(f, "one", &take);
		deluge::playback::begin_pass();
		Run later = history().begin_run(true);
		const StepId newer = commit_rename(f, "two", &later);
		const StepId behind = commit_rename(f, "three", &take);
		expect(std::pair{behind, history().next_undo()}).to_equal(std::pair{first, std::optional{newer}});
		fresh();
	});

	it("folds a write with no room for its step into the newest", _ {
		spec::SongFixture f = spec::make_synth_song();
		fresh();
		const std::string before = name_of(f);
		const StepId step = commit_rename(f, "one");
		{
			const NoRoom no_room;
			expect(commit_rename(f, "two")).to_equal(step);
		}
		(void)history().undo();
		expect(name_of(f)).to_equal(before);
		fresh();
	});

	it("puts back a refused write when no step has room", _ {
		spec::SongFixture f = spec::make_synth_song();
		fresh();
		const std::string before = name_of(f);
		const StepId step = commit_rename(f, "one");
		std::expected<StepId, Error> refused = std::unexpected{Error::NONE};
		{
			const NoRoom no_room;
			Transaction tx{f.song->project};
			rename(f, tx, "two");
			refused = history().commit(std::move(tx), nullptr, NoStep::Refuse);
		}
		expect(std::tuple{refused.error_or(Error::NONE), name_of(f), history().next_undo()})
		    .to_equal(std::tuple{Error::INSUFFICIENT_RAM, std::string{"one"}, std::optional{step}});
		(void)before;
		fresh();
	});

	it("breaks the history of a write with no room under BreakHistory", _ {
		spec::SongFixture f = spec::make_synth_song();
		fresh();
		(void)commit_rename(f, "one");
		StepId got = 99;
		{
			const NoRoom no_room;
			got = commit_rename(f, "two", nullptr, NoStep::BreakHistory);
		}
		expect(std::pair{got, actionLogger.history_broken()}).to_equal(std::pair{kNoStep, true});
		fresh();
	});

	it("refuses a transaction of another model", _ {
		spec::SongFixture f = spec::make_synth_song();
		fresh();
		deluge::project::Song copy = f.song->project;
		std::string violated;
		try {
			const deluge::contract::ExpectViolation scope;
			Transaction tx{copy};
			const LaneWriteScope edit{LaneWrite::Edit};
			copy.output_structure.write(output_of(f), Recorder{tx}.sink<OutputRecords>(copy))->identity.write().name =
			    "copy";
			(void)history().commit(std::move(tx));
		} catch (const deluge::contract::Violation& violation) {
			violated = violation.text.substr(0, 4);
		}
		expect(std::pair{violated, history().next_undo()}).to_equal(std::pair{std::string{"CmMd"}, std::optional<StepId>{}});
		fresh();
	});

	it("gives NO_ERROR_BUT_GET_OUT for an undo with nothing to undo", _ {
		spec::SongFixture f = spec::make_synth_song();
		fresh();
		expect(std::pair{history().undo().error_or(Error::NONE), history().undo_refusal()})
		    .to_equal(std::pair{Error::NO_ERROR_BUT_GET_OUT, Error::NO_ERROR_BUT_GET_OUT});
		fresh();
	});

	it("refuses an undo while a preview is open", _ {
		spec::SongFixture f = spec::make_synth_song();
		fresh();
		(void)commit_rename(f, "one");
		actionLogger.open_preview(actionLogger.newest_serial() + 1, ActionType::MISC);
		const Error refusal = history().undo_refusal();
		actionLogger.close_preview();
		expect(std::pair{refusal, history().undo_refusal()}).to_equal(std::pair{Error::NO_ERROR_BUT_GET_OUT, Error::NONE});
		fresh();
	});

	it("redoes the step it undid", _ {
		spec::SongFixture f = spec::make_synth_song();
		fresh();
		const StepId step = commit_rename(f, "one");
		(void)history().undo();
		expect(std::pair{history().redo().value_or(kNoStep), name_of(f)}).to_equal(std::pair{step, std::string{"one"}});
		fresh();
	});

	it("labels a step by its id", _ {
		spec::SongFixture f = spec::make_synth_song();
		fresh();
		const StepId step = commit_rename(f, "one");
		deluge::model::label_step(step, ActionType::TRACK_EDIT);
		expect(actionLogger.firstAction[BEFORE]->type).to_equal(ActionType::TRACK_EDIT);
		fresh();
	});

	it("drops both lists on a clear", _ {
		spec::SongFixture f = spec::make_synth_song();
		fresh();
		(void)commit_rename(f, "one");
		(void)commit_rename(f, "two");
		(void)history().undo();
		history().clear();
		expect(std::pair{history().next_undo(), history().next_redo()})
		    .to_equal(std::pair{std::optional<StepId>{}, std::optional<StepId>{}});
		fresh();
	});

	it("commits a visit's pairs as the newest step", _ {
		spec::SongFixture f = spec::make_synth_song();
		fresh();
		const std::string before = name_of(f);
		deluge::commands::Visit visit = history().open_visit();
		Transaction tx{f.song->project};
		rename(f, tx, "visited");
		visit.record(std::move(tx));
		const StepId step = visit.commit().value_or(kNoStep);
		expect(history().next_undo()).to_equal(std::optional{step});
		(void)history().undo();
		expect(name_of(f)).to_equal(before);
		fresh();
	});

	it("puts back a cancelled visit's pairs", _ {
		spec::SongFixture f = spec::make_synth_song();
		fresh();
		const std::string before = name_of(f);
		deluge::commands::Visit visit = history().open_visit();
		Transaction tx{f.song->project};
		rename(f, tx, "visited");
		visit.record(std::move(tx));
		expect(std::pair{visit.cancel(), name_of(f)}).to_equal(std::pair{deluge::commands::VisitEnd::PutBack, before});
		fresh();
	});
	it("records a versioned edit's pairs as the StepOpening path does", _ {
		spec::SongFixture f = spec::make_synth_song();
		(void)spec::add_session_synth(f, "SECOND");
		fresh();
		const deluge::project::TrackId first{track_order().front()};
		deluge::edits::Context ctx{*currentSong, currentSong->project};
		deluge::edits::MoveTrack old_way{first, 1};
		expect(deluge::edits::apply(ctx, old_way, deluge::edits::kTrackStep)).to_equal(Error::NONE);
		const auto by_opening = std::pair{newest_order_pairs(), actionLogger.firstAction[BEFORE]->type};
		(void)history().undo();
		history().clear();
		deluge::edits::MoveTrack new_way{first, 1};
		expect(deluge::edits::apply(ctx, new_way, kTrackLabel)).to_equal(Error::NONE);
		expect(std::pair{newest_order_pairs(), actionLogger.firstAction[BEFORE]->type}).to_equal(by_opening);
		fresh();
	});

	it("refuses a write the gate refuses under Refuse, nothing changed", _ {
		spec::SongFixture f = spec::make_synth_song();
		(void)spec::add_session_synth(f, "SECOND");
		fresh();
		const std::vector<uint32_t> before = track_order();
		deluge::edits::Context ctx{*currentSong, currentSong->project};
		deluge::edits::MoveTrack move{deluge::project::TrackId{before.front()}, 1};
		Error got = Error::NONE;
		{
			const ArrangementRecording recording;
			got = deluge::edits::apply(ctx, move, kTrackLabel, nullptr, NoStep::Refuse);
		}
		expect(std::tuple{got, track_order(), history().next_undo()})
		    .to_equal(std::tuple{Error::UNSPECIFIED, before, std::optional<StepId>{}});
		fresh();
	});

	it("folds a plain edit the gate refuses into the newest", _ {
		spec::SongFixture f = spec::make_synth_song();
		fresh();
		const std::string before = name_of(f);
		const StepId step = commit_rename(f, "one");
		deluge::edits::Context ctx{*currentSong, currentSong->project};
		RenameOutput rename_edit{output_of(f), "two"};
		{
			const ArrangementRecording recording;
			expect(deluge::edits::apply(ctx, rename_edit, kTrackLabel)).to_equal(Error::NONE);
		}
		expect(std::pair{name_of(f), history().next_undo()}).to_equal(std::pair{std::string{"two"}, std::optional{step}});
		(void)history().undo();
		expect(name_of(f)).to_equal(before);
		fresh();
	});

	it("breaks the history of a versioned edit the gate refuses under BreakHistory", _ {
		spec::SongFixture f = spec::make_synth_song();
		(void)spec::add_session_synth(f, "SECOND");
		fresh();
		(void)commit_rename(f, "one");
		deluge::edits::Context ctx{*currentSong, currentSong->project};
		deluge::edits::MoveTrack move{deluge::project::TrackId{track_order().front()}, 1};
		{
			const ArrangementRecording recording;
			expect(deluge::edits::apply(ctx, move, kTrackLabel, nullptr, NoStep::BreakHistory)).to_equal(Error::NONE);
		}
		expect(actionLogger.history_broken()).to_be_true();
		fresh();
	});

	it("labels the step a plain edit commits", _ {
		spec::SongFixture f = spec::make_synth_song();
		fresh();
		deluge::edits::Context ctx{*currentSong, currentSong->project};
		RenameOutput rename_edit{output_of(f), "one"};
		expect(deluge::edits::apply(ctx, rename_edit, deluge::model::StepLabel{.type = ActionType::NOTE_EDIT}))
		    .to_equal(Error::NONE);
		expect(actionLogger.firstAction[BEFORE]->type).to_equal(ActionType::NOTE_EDIT);
		fresh();
	});

	it("lets a legacy join of its label join a labelled step", _ {
		spec::SongFixture f = spec::make_synth_song();
		fresh();
		deluge::edits::Context ctx{*currentSong, currentSong->project};
		RenameOutput rename_edit{output_of(f), "one"};
		expect(deluge::edits::apply(ctx, rename_edit, deluge::model::StepLabel{.type = ActionType::NOTE_EDIT}))
		    .to_equal(Error::NONE);
		Action* const labelled = actionLogger.firstAction[BEFORE];
		expect(actionLogger.getNewAction(ActionType::NOTE_EDIT, ActionAddition::ALLOWED)).to_equal(labelled);
		fresh();
	});

	it("joins a run's edits into one step through the helper", _ {
		spec::SongFixture f = spec::make_synth_song();
		fresh();
		const std::string before = name_of(f);
		deluge::edits::Context ctx{*currentSong, currentSong->project};
		Run run = history().begin_run();
		RenameOutput one{output_of(f), "one"};
		RenameOutput two{output_of(f), "two"};
		(void)deluge::edits::apply(ctx, one, kTrackLabel, &run);
		const std::optional<StepId> step = history().next_undo();
		(void)deluge::edits::apply(ctx, two, kTrackLabel, &run);
		expect(history().next_undo()).to_equal(step);
		(void)history().undo();
		expect(name_of(f)).to_equal(before);
		fresh();
	});
	it("applies an edit inside another's transaction as part of it", _ {
		spec::SongFixture f = spec::make_synth_song();
		fresh();
		const std::string before = name_of(f);
		deluge::edits::Context ctx{*currentSong, currentSong->project};
		RenameTwice twice{output_of(f), "inner", "outer"};
		expect(deluge::edits::apply(ctx, twice, kTrackLabel)).to_equal(Error::NONE);
		const std::optional<StepId> step = history().next_undo();
		(void)history().undo();
		expect(std::tuple{name_of(f), history().next_undo(), history().next_redo()})
		    .to_equal(std::tuple{before, std::optional<StepId>{}, step});
		fresh();
	});
	it("leaves the newest step's label alone when a write folds into it", _ {
		spec::SongFixture f = spec::make_synth_song();
		fresh();
		deluge::edits::Context ctx{*currentSong, currentSong->project};
		RenameOutput one{output_of(f), "one"};
		expect(deluge::edits::apply(ctx, one, deluge::model::StepLabel{.type = ActionType::NOTE_EDIT})).to_equal(Error::NONE);
		RenameOutput two{output_of(f), "two"};
		{
			const NoRoom no_room;
			expect(deluge::edits::apply(ctx, two, kTrackLabel)).to_equal(Error::NONE);
		}
		expect(actionLogger.firstAction[BEFORE]->type).to_equal(ActionType::NOTE_EDIT);
		fresh();
	});

	it("records a plain edit's param store pairs as the StepOpening path does", _ {
		spec::SongFixture f = spec::make_synth_song();
		fresh();
		const deluge::project::BackedParamKey key{.owner = deluge::project::OwnerId::instrument(*f.instrument->id()),
		                                          .clip_id = f.clip->id()};
		deluge::edits::Context ctx{*currentSong, currentSong->project};
		SetLpfOffset old_way{key, 1000};
		expect(deluge::edits::apply(ctx, old_way, deluge::edits::StepOpening{.type = ActionType::MISC}))
		    .to_equal(Error::NONE);
		const std::size_t by_opening = newest_pairs_of<deluge::project::BackedParamRecords>();
		history().clear();
		SetLpfOffset new_way{key, 2000};
		expect(deluge::edits::apply(ctx, new_way, kTrackLabel)).to_equal(Error::NONE);
		expect(newest_pairs_of<deluge::project::BackedParamRecords>()).to_equal(by_opening);
		fresh();
	});

	it("gives an undo the step it undid, an empty newest dropped on the way", _ {
		spec::SongFixture f = spec::make_synth_song();
		fresh();
		const StepId step = commit_rename(f, "one");
		expect(actionLogger.getNewAction(ActionType::RECORD, ActionAddition::NOT_ALLOWED)).not_().to_be_null(); // an empty take step, which a revert drops
		expect(history().undo().value_or(kNoStep)).to_equal(step);
		fresh();
	});

	it("refuses a visit's transaction of another model", _ {
		spec::SongFixture f = spec::make_synth_song();
		fresh();
		deluge::project::Song copy = f.song->project;
		deluge::commands::Visit visit = history().open_visit();
		std::string violated;
		try {
			const deluge::contract::ExpectViolation scope;
			Transaction tx{copy};
			const LaneWriteScope edit{LaneWrite::Edit};
			copy.output_structure.write(output_of(f), Recorder{tx}.sink<OutputRecords>(copy))->identity.write().name =
			    "copy";
			visit.record(std::move(tx));
		} catch (const deluge::contract::Violation& violation) {
			violated = violation.text.substr(0, 4);
		}
		expect(violated).to_equal(std::string{"CmVm"});
		(void)visit.cancel();
		fresh();
	});
});
// clang-format on

DELUGE_SPEC(history_facade_spec, history_facade)
