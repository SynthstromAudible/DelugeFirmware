// The history's API over the action logger: a transaction becomes a step, a run's commits join its step while it is
// the newest, a write with no room for a step folds, is refused or breaks the history, and undo, redo, the heads, a
// visit and the clear go through to the logger.

#include "base/error.h"
#include "definitions_cxx.hpp"
#include "gui/ui/ui.h"
#include "gui/views/session_root.h"
#include "model/action/action.h"
#include "model/action/action_logger.h"
#include "model/action/history.h"
#include "model/action/step_views.h"
#include "model/song/song.h"
#include "modulation/action/action_type.h"
#include "playback/recording_pass.h"
#include "project/capture_stores.h"
#include "project/doc_output.h"
#include "project/lane_write_scope.h"
#include "project/recorder.h"
#include "project/song.h"
#include "project/topology/ids.h"
#include "support/song_fixture.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>

#include "cppspec.hpp"
#include "support/spec_main.h"

import deluge.base.contract;
import deluge.project.transaction;
import deluge.commands.history;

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
	changeRootUI(&sessionView);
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
});
// clang-format on

DELUGE_SPEC(history_facade_spec, history_facade)
